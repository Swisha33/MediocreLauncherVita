/*
 * opensles_shim.c -- the slice of OpenSL ES the game uses (PCM buffer-queue
 * players with volume and playback rate), implemented as a software mixer
 * that feeds one stereo output stream.
 */
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "shim.h"

typedef uint32_t SLresult;
#define SL_RESULT_SUCCESS 0
#define SL_RESULT_PARAMETER_INVALID 2
#define SL_RESULT_MEMORY_FAILURE 3
#define SL_RESULT_FEATURE_UNSUPPORTED 12
#define SL_RESULT_BUFFER_INSUFFICIENT 7

#define SL_PLAYSTATE_STOPPED 1
#define SL_PLAYSTATE_PAUSED 2
#define SL_PLAYSTATE_PLAYING 3

/* Interface IDs: the game compares these by address only. */
static const int iid_engine, iid_play, iid_bufferqueue, iid_volume, iid_playbackrate;
const void *SL_IID_ENGINE = &iid_engine;
const void *SL_IID_PLAY = &iid_play;
const void *SL_IID_BUFFERQUEUE = &iid_bufferqueue;
const void *SL_IID_VOLUME = &iid_volume;
const void *SL_IID_PLAYBACKRATE = &iid_playbackrate;

#define MAX_QUEUED 16
#define FRAC_BITS 14

typedef struct {
	const int16_t *data;
	uint32_t frames;
} queued_buffer;

typedef void (*bq_callback)(void *caller, void *context);

typedef struct player {
	/* Each interface is a pointer to its vtable; the game holds &itf. */
	const void *object_itf, *play_itf, *bq_itf, *volume_itf, *rate_itf;
	struct player *next;

	int channels;
	uint32_t sample_rate;
	int state;

	queued_buffer queue[MAX_QUEUED];
	int q_head, q_count;
	uint32_t pos;      /* frame within the head buffer */
	uint32_t frac;     /* fixed-point fraction */
	uint32_t play_index;

	int32_t gain_l, gain_r; /* Q12 */
	int millibel;
	int pan;       /* -1000..1000 */
	int pan_on;
	int mute;
	int rate;      /* permille */

	bq_callback callback;
	void *callback_ctx;
	int pending_callbacks;
} player;

static pthread_mutex_t mix_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t cb_lock;
static player *players;
static pthread_t mix_thread;
static volatile int mix_running;
static volatile int mix_paused;

#define PLAYER_FROM(itf, field) ((player *)((char *)(itf) - offsetof(player, field)))

static void update_gain(player *p) {
	float g = p->mute ? 0.0f : powf(10.0f, (float)p->millibel / 2000.0f);
	float l = g, r = g;
	if (p->millibel <= -9600)
		l = r = 0;
	if (p->pan_on) {
		if (p->pan > 0)
			l *= (1000 - p->pan) / 1000.0f;
		else
			r *= (1000 + p->pan) / 1000.0f;
	}
	p->gain_l = (int32_t)(l * 4096.0f);
	p->gain_r = (int32_t)(r * 4096.0f);
}

/* ---- mixing ------------------------------------------------------------- */

static void mix_player(player *p, int32_t *out, int frames) {
	uint64_t step64 = ((uint64_t)p->sample_rate << FRAC_BITS) / AUDIO_RATE;
	uint32_t step = (uint32_t)(step64 * p->rate / 1000);
	if (!step)
		step = 1;

	while (frames > 0 && p->q_count > 0) {
		queued_buffer *b = &p->queue[p->q_head];
		const int16_t *d = b->data;
		uint32_t pos = p->pos, frac = p->frac, n = b->frames;
		int32_t gl = p->gain_l, gr = p->gain_r;

		if (p->channels == 1) {
			while (frames > 0 && pos < n) {
				int32_t s0 = d[pos], s1 = pos + 1 < n ? d[pos + 1] : s0;
				int32_t s = s0 + (((s1 - s0) * (int32_t)frac) >> FRAC_BITS);
				out[0] += (s * gl) >> 12;
				out[1] += (s * gr) >> 12;
				out += 2;
				frames--;
				frac += step;
				pos += frac >> FRAC_BITS;
				frac &= (1 << FRAC_BITS) - 1;
			}
		} else {
			while (frames > 0 && pos < n) {
				uint32_t nx = pos + 1 < n ? pos + 1 : pos;
				int32_t l0 = d[pos * 2], r0 = d[pos * 2 + 1];
				int32_t l = l0 + (((d[nx * 2] - l0) * (int32_t)frac) >> FRAC_BITS);
				int32_t r = r0 + (((d[nx * 2 + 1] - r0) * (int32_t)frac) >> FRAC_BITS);
				out[0] += (l * gl) >> 12;
				out[1] += (r * gr) >> 12;
				out += 2;
				frames--;
				frac += step;
				pos += frac >> FRAC_BITS;
				frac &= (1 << FRAC_BITS) - 1;
			}
		}

		if (pos >= n) {
			pos -= n;
			p->q_head = (p->q_head + 1) % MAX_QUEUED;
			p->q_count--;
			p->play_index++;
			p->pending_callbacks++;
			if (p->q_count == 0)
				pos = 0;
		}
		p->pos = pos;
		p->frac = frac;
	}
}

static void *mixer_main(void *arg) {
	static int32_t acc[AUDIO_GRAIN * 2];
	static int16_t out[AUDIO_GRAIN * 2];
	(void)arg;

	while (mix_running) {
		memset(acc, 0, sizeof(acc));

		pthread_mutex_lock(&cb_lock);
		pthread_mutex_lock(&mix_lock);
		if (!mix_paused)
			for (player *p = players; p; p = p->next)
				if (p->state == SL_PLAYSTATE_PLAYING)
					mix_player(p, acc, AUDIO_GRAIN);
		pthread_mutex_unlock(&mix_lock);

		/* Tell the game about finished buffers with the mixer unlocked,
		 * since it normally enqueues the next one from the callback. */
		for (;;) {
			player *hit = NULL;
			pthread_mutex_lock(&mix_lock);
			for (player *p = players; p; p = p->next) {
				if (p->pending_callbacks > 0) {
					p->pending_callbacks--;
					hit = p;
					break;
				}
			}
			bq_callback cb = hit ? hit->callback : NULL;
			void *ctx = hit ? hit->callback_ctx : NULL;
			pthread_mutex_unlock(&mix_lock);
			if (!hit)
				break;
			if (cb)
				cb(&hit->bq_itf, ctx);
		}
		pthread_mutex_unlock(&cb_lock);

		for (int i = 0; i < AUDIO_GRAIN * 2; i++) {
			int32_t v = acc[i];
			out[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
		}
		plat_audio_write(out, AUDIO_GRAIN);
	}
	return NULL;
}

static void mixer_start(void) {
	if (mix_running)
		return;
	pthread_mutexattr_t attr;
	pthread_mutexattr_init(&attr);
	pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_init(&cb_lock, &attr);
	pthread_mutexattr_destroy(&attr);

	if (plat_audio_open() < 0) {
		plat_log("audio: no output device, running silent\n");
		return;
	}
	mix_running = 1;
	pthread_attr_t ta;
	pthread_attr_init(&ta);
	/* The games' own mixers run on this thread, from the buffer callback,
	 * and Does Not Commute's keeps several 32 KB buffers on the stack per
	 * call level: 256 KB was not enough for it. */
	pthread_attr_setstacksize(&ta, 2 * 1024 * 1024);
	pthread_create(&mix_thread, &ta, mixer_main, NULL);
	pthread_attr_destroy(&ta);
}

void audio_shim_pause(int paused) { mix_paused = paused; }

/* ---- SLObjectItf (shared by engine, output mix and players) -------------- */

typedef struct {
	const void *object_itf;
	const void *engine_itf;
} simple_object;

static SLresult obj_Realize(void *self, uint32_t async) { (void)self; (void)async; return SL_RESULT_SUCCESS; }
static SLresult obj_Resume(void *self, uint32_t async) { (void)self; (void)async; return SL_RESULT_SUCCESS; }
static SLresult obj_GetState(void *self, uint32_t *state) { (void)self; *state = 2; /* REALIZED */ return SL_RESULT_SUCCESS; }
static SLresult obj_unsupported(void) { return SL_RESULT_FEATURE_UNSUPPORTED; }
static SLresult obj_ok(void) { return SL_RESULT_SUCCESS; }

static SLresult simple_GetInterface(void *self, const void *iid, void *out) {
	simple_object *o = self;
	if (iid == SL_IID_ENGINE && o->engine_itf) {
		*(void **)out = &o->engine_itf;
		return SL_RESULT_SUCCESS;
	}
	*(void **)out = NULL;
	return SL_RESULT_FEATURE_UNSUPPORTED;
}

static void simple_Destroy(void *self) { free(self); }

static const void *const simple_object_vtbl[] = {
	obj_Realize, obj_Resume, obj_GetState, simple_GetInterface, obj_ok, obj_ok, simple_Destroy, obj_ok, obj_unsupported, obj_ok,
};

/* ---- player object ------------------------------------------------------ */

static SLresult player_GetInterface(void *self, const void *iid, void *out) {
	player *p = PLAYER_FROM(self, object_itf);
	void *itf = NULL;
	if (iid == SL_IID_PLAY) itf = &p->play_itf;
	else if (iid == SL_IID_BUFFERQUEUE) itf = &p->bq_itf;
	else if (iid == SL_IID_VOLUME) itf = &p->volume_itf;
	else if (iid == SL_IID_PLAYBACKRATE) itf = &p->rate_itf;
	*(void **)out = itf;
	return itf ? SL_RESULT_SUCCESS : SL_RESULT_FEATURE_UNSUPPORTED;
}

static void player_Destroy(void *self) {
	player *p = PLAYER_FROM(self, object_itf);
	pthread_mutex_lock(&cb_lock);
	pthread_mutex_lock(&mix_lock);
	for (player **pp = &players; *pp; pp = &(*pp)->next) {
		if (*pp == p) {
			*pp = p->next;
			break;
		}
	}
	pthread_mutex_unlock(&mix_lock);
	pthread_mutex_unlock(&cb_lock);
	free(p);
}

static const void *const player_object_vtbl[] = {
	obj_Realize, obj_Resume, obj_GetState, player_GetInterface, obj_ok, obj_ok, player_Destroy, obj_ok, obj_unsupported, obj_ok,
};

/* SLPlayItf */
static SLresult play_SetPlayState(void *self, uint32_t state) {
	player *p = PLAYER_FROM(self, play_itf);
	pthread_mutex_lock(&mix_lock);
	p->state = state;
	if (state == SL_PLAYSTATE_STOPPED) {
		/* Stopping rewinds to the start of the current buffer. */
		p->pos = 0;
		p->frac = 0;
	}
	pthread_mutex_unlock(&mix_lock);
	return SL_RESULT_SUCCESS;
}
static SLresult play_GetPlayState(void *self, uint32_t *state) {
	*state = PLAYER_FROM(self, play_itf)->state;
	return SL_RESULT_SUCCESS;
}
static SLresult play_zero(void *self, uint32_t *out) { (void)self; if (out) *out = 0; return SL_RESULT_SUCCESS; }

static const void *const play_vtbl[] = {
	play_SetPlayState, play_GetPlayState, play_zero, play_zero, obj_ok, obj_ok, play_zero, obj_ok, obj_ok, play_zero, obj_ok, play_zero,
};

/* SLBufferQueueItf */
static SLresult bq_Enqueue(void *self, const void *buffer, uint32_t size) {
	player *p = PLAYER_FROM(self, bq_itf);
	SLresult r = SL_RESULT_SUCCESS;
	pthread_mutex_lock(&mix_lock);
	if (p->q_count >= MAX_QUEUED) {
		r = SL_RESULT_BUFFER_INSUFFICIENT;
	} else {
		queued_buffer *b = &p->queue[(p->q_head + p->q_count) % MAX_QUEUED];
		b->data = buffer;
		b->frames = size / (2 * p->channels);
		p->q_count++;
	}
	pthread_mutex_unlock(&mix_lock);
	return r;
}
static SLresult bq_Clear(void *self) {
	player *p = PLAYER_FROM(self, bq_itf);
	pthread_mutex_lock(&mix_lock);
	p->q_count = 0;
	p->q_head = 0;
	p->pos = 0;
	p->frac = 0;
	p->pending_callbacks = 0;
	pthread_mutex_unlock(&mix_lock);
	return SL_RESULT_SUCCESS;
}
static SLresult bq_GetState(void *self, uint32_t *state) {
	player *p = PLAYER_FROM(self, bq_itf);
	pthread_mutex_lock(&mix_lock);
	state[0] = p->q_count;
	state[1] = p->play_index;
	pthread_mutex_unlock(&mix_lock);
	return SL_RESULT_SUCCESS;
}
static SLresult bq_RegisterCallback(void *self, bq_callback cb, void *ctx) {
	player *p = PLAYER_FROM(self, bq_itf);
	pthread_mutex_lock(&mix_lock);
	p->callback = cb;
	p->callback_ctx = ctx;
	pthread_mutex_unlock(&mix_lock);
	return SL_RESULT_SUCCESS;
}
static const void *const bq_vtbl[] = { bq_Enqueue, bq_Clear, bq_GetState, bq_RegisterCallback };

/* SLVolumeItf */
static SLresult vol_SetVolumeLevel(void *self, int level) {
	player *p = PLAYER_FROM(self, volume_itf);
	p->millibel = (int16_t)level;
	update_gain(p);
	return SL_RESULT_SUCCESS;
}
static SLresult vol_GetVolumeLevel(void *self, int16_t *level) { *level = PLAYER_FROM(self, volume_itf)->millibel; return SL_RESULT_SUCCESS; }
static SLresult vol_GetMaxVolumeLevel(void *self, int16_t *level) { (void)self; *level = 0; return SL_RESULT_SUCCESS; }
static SLresult vol_SetMute(void *self, uint32_t mute) {
	player *p = PLAYER_FROM(self, volume_itf);
	p->mute = mute != 0;
	update_gain(p);
	return SL_RESULT_SUCCESS;
}
static SLresult vol_GetMute(void *self, uint32_t *mute) { *mute = PLAYER_FROM(self, volume_itf)->mute; return SL_RESULT_SUCCESS; }
static SLresult vol_EnableStereoPosition(void *self, uint32_t enable) {
	player *p = PLAYER_FROM(self, volume_itf);
	p->pan_on = enable != 0;
	update_gain(p);
	return SL_RESULT_SUCCESS;
}
static SLresult vol_IsEnabledStereoPosition(void *self, uint32_t *enable) { *enable = PLAYER_FROM(self, volume_itf)->pan_on; return SL_RESULT_SUCCESS; }
static SLresult vol_SetStereoPosition(void *self, int pos) {
	player *p = PLAYER_FROM(self, volume_itf);
	p->pan = (int16_t)pos;
	update_gain(p);
	return SL_RESULT_SUCCESS;
}
static SLresult vol_GetStereoPosition(void *self, int16_t *pos) { *pos = PLAYER_FROM(self, volume_itf)->pan; return SL_RESULT_SUCCESS; }
static const void *const volume_vtbl[] = {
	vol_SetVolumeLevel, vol_GetVolumeLevel, vol_GetMaxVolumeLevel, vol_SetMute, vol_GetMute,
	vol_EnableStereoPosition, vol_IsEnabledStereoPosition, vol_SetStereoPosition, vol_GetStereoPosition,
};

/* SLPlaybackRateItf */
static SLresult rate_SetRate(void *self, int rate) {
	player *p = PLAYER_FROM(self, rate_itf);
	int r = (int16_t)rate;
	if (r < 100) r = 100;
	if (r > 4000) r = 4000;
	p->rate = r;
	return SL_RESULT_SUCCESS;
}
static SLresult rate_GetRate(void *self, int16_t *rate) { *rate = PLAYER_FROM(self, rate_itf)->rate; return SL_RESULT_SUCCESS; }
static SLresult rate_GetProperties(void *self, uint32_t *props) { (void)self; *props = 0; return SL_RESULT_SUCCESS; }
static SLresult rate_GetCapabilities(void *self, int16_t rate, uint32_t *caps) { (void)self; (void)rate; *caps = 0; return SL_RESULT_SUCCESS; }
static SLresult rate_GetRateRange(void *self, uint8_t index, int16_t *min, int16_t *max, int16_t *step, uint32_t *caps) {
	(void)self; (void)index;
	*min = 500;
	*max = 2000;
	*step = 0;
	*caps = 0;
	return SL_RESULT_SUCCESS;
}
static const void *const rate_vtbl[] = { rate_SetRate, rate_GetRate, obj_ok, rate_GetProperties, rate_GetCapabilities, rate_GetRateRange };

/* ---- engine ------------------------------------------------------------- */

typedef struct {
	uint32_t locator_type;
	uint32_t num_buffers;
} locator_bq;

typedef struct {
	uint32_t format_type;
	uint32_t num_channels;
	uint32_t samples_per_sec; /* milliHz */
	uint32_t bits_per_sample;
	uint32_t container_size;
	uint32_t channel_mask;
	uint32_t endianness;
} format_pcm;

typedef struct {
	void *locator;
	void *format;
} data_source;

static SLresult engine_CreateAudioPlayer(void *self, void **out, data_source *src, void *sink, uint32_t n, const void *ids, const void *req) {
	(void)self; (void)sink; (void)n; (void)ids; (void)req;
	format_pcm *fmt = src ? src->format : NULL;
	if (!fmt || fmt->bits_per_sample != 16 || fmt->num_channels < 1 || fmt->num_channels > 2) {
		*out = NULL;
		return SL_RESULT_PARAMETER_INVALID;
	}
	player *p = calloc(1, sizeof(*p));
	if (!p)
		return SL_RESULT_MEMORY_FAILURE;
	p->object_itf = player_object_vtbl;
	p->play_itf = play_vtbl;
	p->bq_itf = bq_vtbl;
	p->volume_itf = volume_vtbl;
	p->rate_itf = rate_vtbl;
	p->channels = fmt->num_channels;
	p->sample_rate = fmt->samples_per_sec / 1000;
	p->state = SL_PLAYSTATE_STOPPED;
	p->rate = 1000;
	update_gain(p);

	pthread_mutex_lock(&mix_lock);
	p->next = players;
	players = p;
	pthread_mutex_unlock(&mix_lock);

	*out = &p->object_itf;
	return SL_RESULT_SUCCESS;
}

static SLresult engine_CreateOutputMix(void *self, void **out, uint32_t n, const void *ids, const void *req) {
	(void)self; (void)n; (void)ids; (void)req;
	simple_object *o = calloc(1, sizeof(*o));
	o->object_itf = simple_object_vtbl;
	*out = &o->object_itf;
	return SL_RESULT_SUCCESS;
}

static const void *const engine_vtbl[] = {
	obj_unsupported, obj_unsupported, engine_CreateAudioPlayer, obj_unsupported, obj_unsupported, obj_unsupported, obj_unsupported,
	engine_CreateOutputMix, obj_unsupported, obj_unsupported, obj_unsupported, obj_unsupported, obj_unsupported, obj_unsupported, obj_unsupported,
};

SLresult slCreateEngine_shim(void **out, uint32_t num_opts, const void *opts, uint32_t n, const void *ids, const void *req) {
	(void)num_opts; (void)opts; (void)n; (void)ids; (void)req;
	simple_object *o = calloc(1, sizeof(*o));
	o->object_itf = simple_object_vtbl;
	o->engine_itf = engine_vtbl;
	*out = &o->object_itf;
	mixer_start();
	return SL_RESULT_SUCCESS;
}
