/* OpenSL ES for a program that mixes its own sound: an engine, an output, and players that take PCM from a
 * queue of buffers and call back when they want more. The console plays it; elsewhere it is only timed. */
#include "host.h"
#include "sound.h"
#include <stddef.h>
#include <stdlib.h>
#include <time.h>

#define PLAYERS 4
#define QUEUE 64
#define AHEAD 3072                                               /* how many samples are handed over before their time */
typedef struct {
    volatile int used, stop, ended, state;                       /* used: 2 once its thread runs; state: 1 stopped, 2 paused, 3 playing */
    uint32_t self, call, context, rate, channels, bits, most;    /* bits: 32 is floating point */
    uint32_t at[QUEUE], size[QUEUE], first, count, index;
} Player;
static Player players[PLAYERS];
static uint32_t busy;
static void lock(void) { for (unsigned n = 0; !guest_cas32(&busy, 0, 1);) host_relax(++n); ACQUIRE; }
static void unlock(void) { RELEASE; __atomic_store_n(&busy, 0, __ATOMIC_RELEASE); }
static void rest(unsigned us) { struct timespec t = { us / 1000000, (long)(us % 1000000) * 1000 }, left; nanosleep(&t, &left); }

/* ---- where the sound goes */
#define RING 16384
static volatile uint32_t skipped, gap;                           /* of every_3ms: late calls, and the longest time without one */
typedef struct { volatile uint32_t played; uint32_t written; volatile int want; uint32_t last, rate; uint64_t start; int16_t *ring[2]; void *voice[2]; } Out;   /* the rings are kept for the next time */
static Out outs[PLAYERS];
#ifdef __WIIU__
#include <coreinit/cache.h>
#include <coreinit/memorymap.h>
#include <coreinit/time.h>
#include <malloc.h>
#include <sndcore2/core.h>
#include <sndcore2/device.h>
#include <sndcore2/voice.h>
/* The system calls this every 3 ms from a thread of its own, on the only processor that may touch voices: they
 * are all taken, watched and given back here. Each repeats its ring for ever, and what has been heard is erased,
 * so that if the program is late there is silence. */
static void every_3ms(void) {
    static OSTime last;
    const OSTime t = OSGetSystemTime();
    const uint32_t us = last ? (uint32_t)OSTicksToMicroseconds(t - last) : 0;
    last = t;
    if (us > 5000) skipped++;
    if (us > gap) gap = us;
    for (Out *o = outs; o < outs + PLAYERS; o++) {
        if (o->want == 1) {
            int ok = 1;
            for (int k = 0; k < 2; k++) ok &= (o->voice[k] = AXAcquireVoice(31, NULL, NULL)) != NULL;
            for (int k = 0; k < 2; k++) {
                AXVoice *v = o->voice[k];
                AXVoiceVeData full = { .volume = 0x8000 };
                AXVoiceDeviceMixData mix[6] = { 0 };
                AXVoiceOffsets at = { .dataType = AX_VOICE_FORMAT_LPCM16, .loopingEnabled = AX_VOICE_LOOP_ENABLED, .loopOffset = 0, .endOffset = RING - 1, .currentOffset = 0, .data = o->ring[k] };
                if (!v) continue;
                if (!ok) { AXFreeVoice(v); continue; }
                mix[k].bus[0].volume = 0x8000;
                AXVoiceBegin(v);
                AXSetVoiceType(v, 0);
                AXSetVoiceVe(v, &full);
                AXSetVoiceDeviceMix(v, AX_DEVICE_TYPE_TV, 0, mix);
                AXSetVoiceDeviceMix(v, AX_DEVICE_TYPE_DRC, 0, mix);
                AXSetVoiceSrcRatio(v, (float)o->rate / (float)AXGetInputSamplesPerSec());
                AXSetVoiceSrcType(v, AX_VOICE_SRC_TYPE_LINEAR);
                AXSetVoiceOffsets(v, &at);
                AXSetVoiceState(v, AX_VOICE_STATE_PLAYING);
                AXVoiceEnd(v);
            }
            o->last = 0;
            o->want = ok ? 2 : -1;
        } else if (o->want == 2) {
            AXVoiceOffsets at;
            AXGetVoiceOffsets(o->voice[0], &at);
            uint32_t now = at.currentOffset % RING, n = (now - o->last) % RING, a = o->last;
            for (uint32_t left = n; left;) {
                uint32_t part = left < RING - a ? left : RING - a;
                for (int k = 0; k < 2; k++) { memset(o->ring[k] + a, 0, 2 * part); DCStoreRange(o->ring[k] + a, 2 * part); }
                left -= part; a = (a + part) % RING;
            }
            o->last = now;
            o->played += n;
        } else if (o->want == 3) {
            for (int k = 0; k < 2; k++) { AXSetVoiceState(o->voice[k], AX_VOICE_STATE_STOPPED); AXFreeVoice(o->voice[k]); }
            o->want = 0;
        }
    }
}
static int started;
void sound_start(void) {                                         /* from the main thread, which is on that processor */
    AXInitParams p = { .renderer = AX_INIT_RENDERER_48KHZ, .pipeline = AX_INIT_PIPELINE_SINGLE };
    if (!AXIsInit()) AXInitWithParams(&p);
    AXRegisterAppFrameCallback(every_3ms);
    started = 1;
}
void sound_end(void) { if (started) { AXDeregisterAppFrameCallback(every_3ms); AXQuit(); started = 0; } }
static int16_t *ring(void) {                                     /* the sound processor can not see across 512 MiB */
    for (int k = 0; k < 8; k++) {
        int16_t *p = memalign(64, 2 * RING);
        uint32_t at = p ? OSEffectiveToPhysical((uint32_t)p) : 0;
        if (!p || at >> 29 == (at + 2 * RING - 1) >> 29) return p;
    }
    return 0;
}
static int out_open(Out *o) {
    if (!started) return 0;
    for (int k = 0; k < 2; k++) {
        if (!o->ring[k] && !(o->ring[k] = ring())) return 0;
        memset(o->ring[k], 0, 2 * RING);
        DCStoreRange(o->ring[k], 2 * RING);
    }
    o->want = 1;
    for (int k = 0; k < 500 && o->want == 1; k++) rest(1000);
    return o->want == 2;
}
static void out_close(Out *o) { if (o->want == 2) { o->want = 3; for (int k = 0; k < 100 && o->want == 3; k++) rest(1000); } }
static uint32_t heard(Out *o) { return o->played; }
static void out_at(Out *o, uint32_t at, int left, int right) { at %= RING; o->ring[0][at] = (int16_t)left; o->ring[1][at] = (int16_t)right; }
static void out_done(Out *o, uint32_t from, uint32_t n) {
    from %= RING;
    uint32_t part = n < RING - from ? n : RING - from;
    for (int k = 0; k < 2; k++) { DCStoreRange(o->ring[k] + from, 2 * part); if (n > part) DCStoreRange(o->ring[k], 2 * (n - part)); }
}
#else
void sound_start(void) { }
void sound_end(void) { }
static int out_open(Out *o) { o->want = 2; o->start = guest_ticks(); return 1; }
static void out_close(Out *o) { o->want = 0; }
static uint32_t heard(Out *o) { return (uint32_t)((guest_ticks() - o->start) / 1000 * o->rate / 1000000); }
static void out_at(Out *o, uint32_t at, int left, int right) { (void)o; (void)at; (void)left; (void)right; }
static void out_done(Out *o, uint32_t from, uint32_t n) { (void)o; (void)from; (void)n; }
#endif

/* how it goes: what the program hands over, and what becomes of it */
static volatile uint32_t pieces, loud, loudest, late;             /* and how often the system did not call in time, and the longest wait */
void sound_tell(void) {
    for (int k = 0; k < PLAYERS; k++) if (players[k].used == 2)
        host_sayf("sound: %u pieces, %u of them not silent, the loudest sample %u of 32768; %u samples written, %u played, late %u times; the console %u times, the longest %u us; state %d", (unsigned)pieces, (unsigned)loud, (unsigned)loudest,
            (unsigned)outs[k].written, (unsigned)heard(&outs[k]), (unsigned)late, (unsigned)skipped, (unsigned)gap, players[k].state);
    pieces = loud = loudest = late = skipped = gap = 0;
}
/* the last ten seconds, to listen to them somewhere else */
#define KEPT (48000u * 2 * 10)
static int16_t *kept;
static uint32_t kept_at;
static volatile int keeping;
int sound_keep(const int16_t **from, uint32_t *at, uint32_t *n) { if (!kept) return 0; keeping = 1; *from = kept; *at = kept_at; *n = KEPT; return 1; }
void sound_kept(void) { keeping = 0; }
static void keep(int v) { stu16(ADDR(kept + kept_at), (uint16_t)v); if (++kept_at == KEPT) kept_at = 0; }
static int clip(float v) { return v >= 1 ? 32767 : v <= -1 ? -32768 : (int)(v * 32767); }
static int sample(const Player *p, uint32_t at) { return p->bits == 16 ? (int16_t)ldu16(at) : p->bits == 8 ? (ldu8(at) - 128) * 256 : clip(ldf32(at)); }
/* A buffer, when its time comes: it returns once it has been handed over. If nothing plays, the clock still runs. */
static void put(Player *p, Out *o, int real, uint32_t at, uint32_t size) {
    uint32_t each = p->channels * p->bits / 8, n = size / each;
    while (n && !p->stop) {
        uint32_t part = n < 1024 ? n : 1024;
        if (!real) rest((unsigned)((uint64_t)part * 1000000 / p->rate));
        else {
            unsigned waited = 0;
            while ((int32_t)(o->written - heard(o)) > AHEAD && !p->stop && waited < 300) { rest(1000); waited++; }
            if ((int32_t)(o->written - heard(o)) < 0) { o->written = heard(o) + 192; late++; }    /* late: go on from now */
            if (waited < 300) {                                  /* otherwise the console has stopped listening, as in the HOME menu */
                uint32_t most = 0;
                for (uint32_t k = 0; k < part; k++) {
                    const int l = sample(p, at + k * each), r = sample(p, at + k * each + (p->channels > 1 ? p->bits / 8 : 0));
                    const uint32_t a = (uint32_t)abs(l), b = (uint32_t)abs(r);
                    if (a > most) most = a;
                    if (b > most) most = b;
                    out_at(o, o->written + k, l, r);
                    if (kept && !keeping) { keep(l); keep(r); }
                }
                pieces++; loud += most > 0;
                if (most > loudest) loudest = most;
                out_done(o, o->written, part);
                o->written += part;
            }
        }
        at += part * each;
        n -= part;
    }
}

/* ---- the objects. In the guest's memory: a pointer to a table of functions for each interface, then ours. */
enum { OBJECT, ENGINE, PLAY, BUFFERS, SETUP, FACES };
#define FACE(o, f) ((o) + 8 * (f))
#define MINE 48                                                  /* 1 an engine, 2 an output, 3 a player; and which player */
#define OF(face) (X(0) - 8 * (face))
#define PLAYER(face) (&players[*PTR(uint32_t, OF(face) + MINE + 4) % PLAYERS])
static uint32_t table(int face);
static uint32_t object(uint32_t kind, uint32_t which) {
    uint32_t o = guest_block(64, 16);
    if (!o) return 0;
    memset(PTR(void, o), 0, 64);
    for (int f = 0; f < FACES; f++) stu64(FACE(o, f), table(f));
    PTR(uint32_t, o + MINE)[0] = kind;
    PTR(uint32_t, o + MINE)[1] = which;
    return o;
}
static uint32_t missing(const char *what, uint32_t n) { host_sayf("sound: %s %u is not here", what, (unsigned)n); return 12; }

static void playing(Ctx *c) {
    Player *p = &players[X(0)];
    Out *o = &outs[X(0)];
    memset(o, 0, offsetof(Out, ring));
    o->rate = p->rate;
    int real = out_open(o);
    if (!kept) kept = calloc(KEPT, sizeof *kept);
    host_sayf("sound: %u Hz, %u channels, %u bits%s", (unsigned)p->rate, (unsigned)p->channels, (unsigned)p->bits, real ? "" : ", not heard");
    while (!p->stop) {
        lock();
        int ready = p->state == 3 && p->count;
        uint32_t at = p->at[p->first], size = p->size[p->first];
        unlock();
        if (!ready) { rest(2000); continue; }
        put(p, o, real, at, size);
        lock();
        if (p->count && p->at[p->first] == at) { p->first = (p->first + 1) % QUEUE; p->count--; p->index++; }
        unlock();
        if (p->call && !p->stop) { c->x[0] = FACE(p->self, BUFFERS); c->x[1] = p->context; guest_callback(c, p->call); }
    }
    out_close(o);
    p->ended = 1;
    RET(0);
}

/* the object: realize, find its interfaces, destroy */
I(ok) { RET(0); }
I(nothing) { RET(missing("function", X(0) & 7)); }
I(state) { stu32(X(1), 2); RET(0); }                             /* ready */
I(interface) {
    static const char *const names[] = { "SL_IID_OBJECT", "SL_IID_ENGINE", "SL_IID_PLAY", "SL_IID_BUFFERQUEUE", "SL_IID_ANDROIDCONFIGURATION", "SL_IID_ANDROIDSIMPLEBUFFERQUEUE" };
    for (int f = 0; f < 6; f++) if (X(1) && X(1) == ldu32(host_data(names[f]))) { stu64(X(2), FACE(OF(OBJECT), f == 5 ? BUFFERS : f)); RET(0); return; }
    RET(missing("interface", X(1) ? ldu32(X(1)) : 0));
}
I(realize) {
    uint32_t *mine = PTR(uint32_t, OF(OBJECT) + MINE), id = 0;
    if (mine[0] == 3 && players[mine[1]].used == 1) {
        Player *p = &players[mine[1]];
        uint32_t at = guest_block(16, 16);
        Ctx t = *c;
        t.x[0] = at; t.x[1] = 0; t.x[2] = guest_export(playing); t.x[3] = mine[1];
        p->used = 2;
        if (at) { guest_find_import("pthread_create")(&t); id = (uint32_t)t.x[0]; guest_unblock(at); }
        if (!at || id) { p->used = 1; RET(4); return; }
    }
    RET(0);
}
I(destroy) {
    uint32_t o = OF(OBJECT), *mine = PTR(uint32_t, o + MINE);
    if (mine[0] == 3) {
        Player *p = &players[mine[1]];
        p->stop = 1;
        for (int k = 0; k < 1000 && p->used == 2 && !p->ended; k++) rest(1000);
        p->used = 0;
    }
    guest_unblock(o);
}

/* the engine makes the others */
I(make_output) { uint32_t o = object(2, 0); if (X(1) && o) stu64(X(1), o); RET(o ? 0 : 3); }
I(make_player) {
    uint32_t from = ldu32(X(2)), pcm = ldu32(X(2) + 8), kind = ldu32(pcm), k = 0;     /* the source: where from, and as what */
    uint32_t channels = ldu32(pcm + 4), rate = ldu32(pcm + 8) / 1000, bits = ldu32(pcm + 12), most = ldu32(from + 4);
    if ((kind != 2 && kind != 4) || channels - 1 > 7 || rate < 4000 || rate > 192000 || (bits != 8 && bits != 16 && bits != 32)) { host_sayf("sound: a format that is not known: %u, %u channels, %u Hz, %u bits", (unsigned)kind, (unsigned)channels, (unsigned)rate, (unsigned)bits); RET(9); return; }
    lock();
    while (k < PLAYERS && players[k].used) k++;
    if (k < PLAYERS) { memset(&players[k], 0, sizeof *players); players[k].used = 1; }
    unlock();
    uint32_t o = k < PLAYERS ? object(3, k) : 0;
    if (!o) { if (k < PLAYERS) players[k].used = 0; RET(3); return; }
    Player *p = &players[k];
    p->self = o; p->state = 1; p->rate = rate; p->channels = channels; p->bits = bits; p->most = most - 1 < QUEUE ? most : QUEUE;
    stu64(X(1), o);
    RET(0);
}
I(none) { stu32(X(1), 0); RET(0); }

/* the player */
I(set_state) { PLAYER(PLAY)->state = (int)X(1); RET(X(1) - 1 < 3 ? 0 : 2); }
I(get_state) { stu32(X(1), (uint32_t)PLAYER(PLAY)->state); RET(0); }
I(length) { stu32(X(1), 0xffffffffu); RET(0); }                  /* not known */
I(position) { Player *p = PLAYER(PLAY); stu32(X(1), (uint32_t)((uint64_t)heard(&outs[p - players]) * 1000 / p->rate)); RET(0); }

I(enqueue) {
    Player *p = PLAYER(BUFFERS);
    lock();
    int full = p->count >= p->most;
    if (!full) { uint32_t k = (p->first + p->count++) % QUEUE; p->at[k] = X(1); p->size[k] = X(2); }
    unlock();
    RET(full ? 7 : 0);
}
I(clear) { Player *p = PLAYER(BUFFERS); lock(); p->count = 0; unlock(); RET(0); }
I(queued) { Player *p = PLAYER(BUFFERS); lock(); stu32(X(1), p->count); stu32(X(1) + 4, p->index); unlock(); RET(0); }
I(set_call) { Player *p = PLAYER(BUFFERS); p->call = X(1); p->context = X(2); RET(0); }

static uint32_t table(int face) {
    static void (*const fns[FACES][16])(Ctx *) = {
        { i_realize, i_ok, i_state, i_interface, i_ok, i_ok, i_destroy, i_ok, i_ok, i_ok },
        { i_nothing, i_nothing, i_make_player, i_nothing, i_nothing, i_nothing, i_nothing, i_make_output, i_nothing, i_nothing, i_none, i_nothing, i_none, i_nothing, i_nothing },
        { i_set_state, i_get_state, i_length, i_position, i_ok, i_ok, i_none, i_ok, i_ok, i_none, i_ok, i_none },
        { i_enqueue, i_clear, i_queued, i_set_call },
        { i_ok, i_nothing, i_nothing, i_nothing } };
    static uint32_t made[FACES];
    if (!made[face]) {
        uint32_t t = guest_block(16 * 8, 16);
        if (!t) return 0;
        for (int k = 0; k < 16; k++) stu64(t + 8 * k, fns[face][k] ? guest_export(fns[face][k]) : 0);
        made[face] = t;
    }
    return made[face];
}
I(slCreateEngine) { uint32_t o = object(1, 0); if (o) stu64(X(0), o); RET(o ? 0 : 3); }
const HostFn host_sound[] = { F(slCreateEngine) };
const unsigned host_sound_count = 1;
