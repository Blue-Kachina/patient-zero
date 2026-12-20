/*
Patient Zero M3a host driver (TEST ONLY - staged only into an isolated portable OBS)
SPDX-License-Identifier: GPL-2.0-or-later

Automates docs/09 T08 and the libobs lifecycle part of T12 without the GUI:
  1. waits for the scene-collection source "Patient Zero A" (patient_zero_audio_v1, output vector A)
  2. idle: mix track 1 must be exact silence with no publisher (global audio devices disabled)
  3. stereo-id publisher (since M5 the product converts with libsamplerate, so content is measured,
     not compared bit-for-bit; docs/06): at 44.1, 48 and 96 kHz senders the source capture must
     carry L 997 Hz / R 1499 Hz at -20 dBFS (+-0.5 dB), no swap, other tone < -60 dBc, no hole in
     the stream; mute, track selection and a -6 dB gain filter observed on the source and on mix
     tracks 1/2. Bit-exact transport stays covered without OBS by the ipc_m3a-* CTest scenarios.
  4. bursts publisher: records mix track 1 to a 16-bit WAV for verification/audio_check.py
  5. lifecycle: 100 create/activate/remove cycles during live submission (filters, property
     sheets, route changes, duplicate references, scene switches), resource trend, then restores.
The script reacts to "SBDRV want=..." lines by starting the matching publisher.
Output directory: environment variable SB_DRV_OUT.

M4 mode (SB_DRV_MODE=m4, docs/09 T11 recording drill, one take per OBS launch):
  waits for LIVE from the real VST3 sender, records mix track 1 (16-bit WAV), asks the script to
  start the clip ("want=play"), records SB_DRV_RECORD_MS more, stops, reports receiver stats.
  The take name comes from SB_DRV_TAKE.

Soak mode (SB_DRV_MODE=soak, docs/09 T20): waits for LIVE, settles, adds a private synthetic
  colour canvas (never a screen or device capture), records with obs_x264 + AAC into an MKV
  (SB_DRV_NO_ENCODE disables the encoder), writes one CSV row per second for SB_DRV_SOAK_S seconds
  (receiver status, process CPU, memory, handles, threads, lagged and dropped frames) and checks
  for zero gaps, starvations, overruns and re-anchors after priming.
*/
#define _USE_MATH_DEFINES
#include <obs-module.h>
#include <media-io/audio-io.h>
#include <util/platform.h>
#include <util/threading.h>
#include <plugin-support.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

#define SRC_NAME "Patient Zero A"

static pthread_t g_thread;
static bool g_thread_started = false;
static volatile long g_stop = 0;
static int g_failures = 0;

#define LOG(...) obs_log(LOG_INFO, "SBDRV " __VA_ARGS__)
#define CHECK(cond, ...)                                     \
	do {                                                 \
		if (cond) {                                  \
			obs_log(LOG_INFO, "SBDRV ok   " __VA_ARGS__);   \
		} else {                                     \
			obs_log(LOG_WARNING, "SBDRV FAIL " __VA_ARGS__); \
			g_failures++;                        \
		}                                            \
	} while (0)

static bool sleep_ms(int ms)
{
	for (int t = 0; t < ms; t += 10) {
		if (os_atomic_load_long(&g_stop))
			return false;
		os_sleep_ms(10);
	}
	return !os_atomic_load_long(&g_stop);
}

/* ---- status through the source's proc handler --------------------------------------- */
struct status {
	char code[16];
	long long route, buffered, submissions, audio_blocks, gaps, attaches, lease_busy, late_p99_us, late_max_us,
		submit_max_us, timing_discontinuities, starvations;
	long long overruns, tail_pads, suspected_starvations, convert_faults, depth_min, depth_max, input_rate;
	double correction_ppm;
	bool active;
};

static bool get_status(obs_source_t *src, struct status *st)
{
	memset(st, 0, sizeof(*st));
	calldata_t cd = {0};
	proc_handler_t *ph = obs_source_get_proc_handler(src);
	if (!proc_handler_call(ph, "patient_zero_status", &cd)) {
		calldata_free(&cd);
		return false;
	}
	const char *code = calldata_string(&cd, "status");
	snprintf(st->code, sizeof(st->code), "%s", code ? code : "?");
	st->route = calldata_int(&cd, "route");
	st->active = calldata_bool(&cd, "active");
	st->buffered = calldata_int(&cd, "buffered");
	st->submissions = calldata_int(&cd, "submissions");
	st->audio_blocks = calldata_int(&cd, "audio_blocks");
	st->gaps = calldata_int(&cd, "gaps");
	st->attaches = calldata_int(&cd, "attaches");
	st->lease_busy = calldata_int(&cd, "lease_busy");
	st->late_p99_us = calldata_int(&cd, "late_p99_us");
	st->late_max_us = calldata_int(&cd, "late_max_us");
	st->submit_max_us = calldata_int(&cd, "submit_max_us");
	st->timing_discontinuities = calldata_int(&cd, "timing_discontinuities");
	st->starvations = calldata_int(&cd, "starvations");
	st->overruns = calldata_int(&cd, "overruns");
	st->tail_pads = calldata_int(&cd, "tail_pads");
	st->suspected_starvations = calldata_int(&cd, "suspected_starvations");
	st->convert_faults = calldata_int(&cd, "convert_faults");
	st->depth_min = calldata_int(&cd, "depth_min");
	st->depth_max = calldata_int(&cd, "depth_max");
	st->input_rate = calldata_int(&cd, "input_rate");
	st->correction_ppm = calldata_float(&cd, "correction_ppm");
	calldata_free(&cd);
	return true;
}

static bool wait_status(obs_source_t *src, const char *code, int timeout_ms, struct status *out)
{
	struct status st;
	for (int t = 0; t <= timeout_ms; t += 20) {
		if (get_status(src, &st) && strcmp(st.code, code) == 0) {
			if (out)
				*out = st;
			return true;
		}
		if (!sleep_ms(20))
			return false;
	}
	if (out)
		*out = st;
	return false;
}

/* ---- source capture: stereo-id tone analysis ---------------------------------------- */
#define CAP_FRAMES (48000 * 3) /* 3 s at the highest supported mix rate */
/* OBS mix rate, read once at driver start (decision R5: 44.1 or 48 kHz). Captures and tone
   analysis run at this rate, after libobs has resampled the source's 48 kHz packets. */
static long long g_hz = 48000;
struct capture {
	CRITICAL_SECTION cs;
	long long calls, muted_calls, nonmono, frames;
	long long zero_run, worst_zero_run; /* exact-zero frames after the first audio frame */
	bool started;
	uint64_t last_ts;
	float l[CAP_FRAMES], r[CAP_FRAMES];
};
static struct capture g_cap;

static void capture_cb(void *param, obs_source_t *source, const struct audio_data *ad, bool muted)
{
	UNUSED_PARAMETER(source);
	struct capture *c = param;
	EnterCriticalSection(&c->cs);
	c->calls++;
	if (muted)
		c->muted_calls++;
	if (c->last_ts && ad->timestamp <= c->last_ts)
		c->nonmono++;
	c->last_ts = ad->timestamp;
	const float *l = (const float *)ad->data[0];
	const float *r = (const float *)ad->data[1];
	for (uint32_t i = 0; i < ad->frames; i++) {
		const bool zero = l[i] == 0.0f && r[i] == 0.0f;
		if (!c->started && zero)
			continue;
		c->started = true;
		if (zero) {
			if (++c->zero_run > c->worst_zero_run)
				c->worst_zero_run = c->zero_run;
		} else {
			c->zero_run = 0;
		}
		if (c->frames < CAP_FRAMES) {
			c->l[c->frames] = l[i];
			c->r[c->frames] = r[i];
		}
		c->frames++;
	}
	LeaveCriticalSection(&c->cs);
}

static void cap_reset(void)
{
	EnterCriticalSection(&g_cap.cs);
	g_cap.calls = g_cap.muted_calls = g_cap.nonmono = g_cap.frames = 0;
	g_cap.zero_run = g_cap.worst_zero_run = 0;
	g_cap.started = false;
	LeaveCriticalSection(&g_cap.cs);
}

/* Flat-top-windowed amplitude of one frequency (at the mix rate g_hz) in dB relative to 0.1 (-20 dBFS).
   Flat-top keeps the level exact while drift correction shifts the tone by a fraction of a bin. */
static double tone_db(const float *x, long long n, double hz)
{
	double re = 0, im = 0, ws = 0;
	for (long long i = 0; i < n; i++) {
		const double t = 2 * M_PI * (double)i / (double)(n - 1);
		const double w = 0.21557895 - 0.41663158 * cos(t) + 0.277263158 * cos(2 * t) - 0.083578947 * cos(3 * t) +
				 0.006947368 * cos(4 * t);
		const double ph = 2 * M_PI * hz * (double)i / (double)g_hz;
		re += w * x[i] * cos(ph);
		im += w * x[i] * sin(ph);
		ws += w;
	}
	const double a = 2.0 * sqrt(re * re + im * im) / ws;
	return 20.0 * log10((a > 1e-12 ? a : 1e-12) / 0.1);
}

struct tones {
	double l997, r1499, l1499, r997;
	long long frames, worst_zero_run;
};

/* Caller holds g_cap.cs. Analyses 0.25 s of buffered output, 0.5 s in. */
static struct tones cap_tones(void)
{
	struct tones t = {-240, -240, -240, -240, g_cap.frames, g_cap.worst_zero_run};
	const long long off = g_hz / 2, n = g_hz / 4;
	if (g_cap.frames >= g_hz) {
		t.l997 = tone_db(g_cap.l + off, n, 997.0);
		t.r1499 = tone_db(g_cap.r + off, n, 1499.0);
		t.l1499 = tone_db(g_cap.l + off, n, 1499.0) - t.l997;
		t.r997 = tone_db(g_cap.r + off, n, 997.0) - t.r1499;
	}
	return t;
}

/* ---- mix tracks: energy per track ---------------------------------------------------- */
struct mixmon {
	volatile long long nonzero[2];
	volatile long long frames[2];
};
static struct mixmon g_mix;

static void mix_cb(void *param, size_t mix_idx, struct audio_data *data)
{
	struct mixmon *m = param;
	if (mix_idx > 1)
		return;
	const float *l = (const float *)data->data[0];
	const float *r = (const float *)data->data[1];
	long long nz = 0;
	for (uint32_t i = 0; i < data->frames; i++)
		if (l[i] != 0.0f || r[i] != 0.0f)
			nz++;
	InterlockedExchangeAdd64(&m->nonzero[mix_idx], nz);
	InterlockedExchangeAdd64(&m->frames[mix_idx], data->frames);
}

static void mix_reset(void)
{
	InterlockedExchange64(&g_mix.nonzero[0], 0);
	InterlockedExchange64(&g_mix.nonzero[1], 0);
	InterlockedExchange64(&g_mix.frames[0], 0);
	InterlockedExchange64(&g_mix.frames[1], 0);
}

/* ---- resources ------------------------------------------------------------------------- */
struct res {
	unsigned long long private_kb;
	unsigned long handles, threads;
};
static void sample_res(struct res *r)
{
	PROCESS_MEMORY_COUNTERS_EX pmc = {0};
	GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&pmc, sizeof(pmc));
	r->private_kb = pmc.PrivateUsage / 1024;
	GetProcessHandleCount(GetCurrentProcess(), &r->handles);
	r->threads = 0;
	DWORD pid = GetCurrentProcessId();
	HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	if (snap != INVALID_HANDLE_VALUE) {
		THREADENTRY32 te = {.dwSize = sizeof(te)};
		for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te))
			if (te.th32OwnerProcessID == pid)
				r->threads++;
		CloseHandle(snap);
	}
}

/* ---- phases ---------------------------------------------------------------------------- */
static obs_source_t *find_scene_source(void)
{
	for (int t = 0; t < 600; t++) { /* up to 60 s for the frontend to load the collection */
		obs_source_t *s = obs_get_source_by_name(SRC_NAME);
		if (s) {
			if (strcmp(obs_source_get_id(s), "patient_zero_audio_v1") == 0)
				return s;
			obs_source_release(s);
		}
		if (!sleep_ms(100))
			return NULL;
	}
	return NULL;
}

/* One stereo-id sender at `rate`: content through the converter, then publisher retirement. */
static void tones_at(obs_source_t *src, int rate, bool controls)
{
	struct status st;
	LOG("want=tones-%d", rate);
	CHECK(wait_status(src, "LIVE", 15000, &st), "%d Hz: LIVE on route A after publisher start (got %s)", rate,
	      st.code);
	sleep_ms(1000);
	cap_reset();
	mix_reset();
	sleep_ms(2500);
	EnterCriticalSection(&g_cap.cs);
	const struct tones t = cap_tones();
	const long long nonmono = g_cap.nonmono;
	LeaveCriticalSection(&g_cap.cs);
	CHECK(t.frames > 2 * g_hz && fabs(t.l997) <= 0.5 && fabs(t.r1499) <= 0.5,
	      "%d Hz sender: source carries L 997 Hz %+.3f dB, R 1499 Hz %+.3f dB re -20 dBFS (%lld frames)", rate,
	      t.l997, t.r1499, t.frames);
	CHECK(t.l1499 < -60.0 && t.r997 < -60.0, "%d Hz sender: no swap, other tone %.1f / %.1f dBc", rate, t.l1499,
	      t.r997);
	CHECK(t.worst_zero_run < g_hz / 1000 && nonmono == 0,
	      "%d Hz sender: continuous (longest exact-zero run %lld frames), timestamps monotonic (%lld bad)", rate,
	      t.worst_zero_run, nonmono);
	CHECK(g_mix.nonzero[0] > 0, "%d Hz sender: source reaches mix track 1 (%lld nonzero frames)", rate,
	      g_mix.nonzero[0]);

	if (controls) {
		/* Mute */
		obs_source_set_muted(src, true);
		sleep_ms(300);
		cap_reset();
		mix_reset();
		sleep_ms(1000);
		CHECK(g_cap.calls > 0 && g_cap.muted_calls == g_cap.calls,
		      "muted: capture callbacks flagged muted (%lld/%lld)", g_cap.muted_calls, g_cap.calls);
		CHECK(g_mix.nonzero[0] == 0, "muted: mix track 1 silent (%lld nonzero)", g_mix.nonzero[0]);
		CHECK(get_status(src, &st) && strcmp(st.code, "LIVE") == 0, "muted source keeps consuming (status %s)",
		      st.code);
		obs_source_set_muted(src, false);
		sleep_ms(300);
		mix_reset();
		sleep_ms(500);
		CHECK(g_mix.nonzero[0] > 0, "unmuted: mix track 1 has audio again");

		/* Track selection */
		const uint32_t mixers = obs_source_get_audio_mixers(src);
		obs_source_set_audio_mixers(src, 0x1);
		sleep_ms(300);
		mix_reset();
		sleep_ms(800);
		CHECK(g_mix.nonzero[0] > 0 && g_mix.nonzero[1] == 0, "tracks=1: track 1 audio, track 2 silent (%lld/%lld)",
		      g_mix.nonzero[0], g_mix.nonzero[1]);
		obs_source_set_audio_mixers(src, 0x2);
		sleep_ms(300);
		mix_reset();
		sleep_ms(800);
		CHECK(g_mix.nonzero[0] == 0 && g_mix.nonzero[1] > 0, "tracks=2: track 1 silent, track 2 audio (%lld/%lld)",
		      g_mix.nonzero[0], g_mix.nonzero[1]);
		obs_source_set_audio_mixers(src, mixers);

		/* Gain filter -6 dB */
		obs_data_t *fs = obs_data_create();
		obs_data_set_double(fs, "db", -6.0);
		obs_source_t *gain = obs_source_create_private("gain_filter", "SB test gain", fs);
		obs_data_release(fs);
		CHECK(gain != NULL, "gain filter created");
		if (gain) {
			obs_source_filter_add(src, gain);
			sleep_ms(300);
			cap_reset();
			sleep_ms(1500);
			EnterCriticalSection(&g_cap.cs);
			const struct tones g = cap_tones();
			LeaveCriticalSection(&g_cap.cs);
			CHECK(fabs(g.l997 - t.l997 + 6.0) <= 0.05 && fabs(g.r1499 - t.r1499 + 6.0) <= 0.05,
			      "filter effective on the source path: L %+.3f dB, R %+.3f dB relative to unfiltered (want -6.0)",
			      g.l997 - t.l997, g.r1499 - t.r1499);
			obs_source_filter_remove(src, gain);
			obs_source_release(gain);
			sleep_ms(300);
			cap_reset();
			sleep_ms(1500);
			EnterCriticalSection(&g_cap.cs);
			const struct tones u = cap_tones();
			LeaveCriticalSection(&g_cap.cs);
			CHECK(fabs(u.l997 - t.l997) <= 0.05 && fabs(u.r1499 - t.r1499) <= 0.05,
			      "filter removed: level restored (L %+.3f dB, R %+.3f dB)", u.l997 - t.l997, u.r1499 - t.r1499);
		}
	}
	get_status(src, &st);
	LOG("stats live %d Hz: buffered=%lld gaps=%lld starvations=%lld late_p99_us=%lld late_max_us=%lld submit_max_us=%lld timing_disc=%lld",
	    rate, st.buffered, st.gaps, st.starvations, st.late_p99_us, st.late_max_us, st.submit_max_us,
	    st.timing_discontinuities);
	LOG("want=tones-%d-stop", rate);
	CHECK(wait_status(src, "WAIT", 15000, &st) || strcmp(st.code, "STALE") == 0,
	      "%d Hz publisher closed first: source returns to WAIT (got %s)", rate, st.code);
}

static void phase_content(obs_source_t *src)
{
	struct status st;
	/* Idle: no publisher yet. */
	CHECK(wait_status(src, "WAIT", 10000, &st), "idle status WAIT with no publisher (got %s)", st.code);
	mix_reset();
	sleep_ms(1500);
	CHECK(g_mix.frames[0] > g_hz && g_mix.nonzero[0] == 0,
	      "idle mix track 1 is exact silence (%lld frames, %lld nonzero) - global audio devices disabled",
	      g_mix.frames[0], g_mix.nonzero[0]);
	tones_at(src, 48000, true);
	tones_at(src, 44100, false);
	tones_at(src, 96000, false);
	/* M6: the property sheet carries the docs/02 diagnostics block (host-native text info). */
	obs_properties_t *props = obs_source_properties(src);
	obs_property_t *details = props ? obs_properties_get(props, "details") : NULL;
	const char *text = details ? obs_property_description(details) : NULL;
	CHECK(text && strstr(text, "last error") && strstr(text, "pre-pop depth") && strstr(text, "correction") &&
		      strstr(text, "Lateness") && strstr(text, "Reconnects") && strstr(text, "fades"),
	      "properties show the diagnostics block: %s", text ? text : "(missing)");
	obs_properties_destroy(props);
}

static void phase_record(obs_source_t *src, const char *dir)
{
	char path[1024];
	snprintf(path, sizeof(path), "%s/t08-track1.wav", dir);
	obs_data_t *s = obs_data_create();
	obs_data_set_string(s, "url", path);
	obs_data_set_string(s, "format_name", "wav");
	obs_data_set_string(s, "audio_encoder", "pcm_s16le");
	obs_output_t *out = obs_output_create("ffmpeg_output", "SB T08 recorder", s, NULL);
	obs_data_release(s);
	CHECK(out != NULL, "recording output created");
	if (!out)
		return;
	obs_output_set_mixers(out, 0x1); /* track 1 only */
	const bool started = obs_output_start(out);
	CHECK(started, "recording to %s started", path);
	if (!started) {
		obs_output_release(out);
		return;
	}
	sleep_ms(500);
	LOG("want=bursts");
	struct status st;
	CHECK(wait_status(src, "LIVE", 15000, &st), "LIVE for the bursts publisher (got %s)", st.code);
	/* The publisher plays 20 s of zeros and 12 s of markers, then retires. Log the receiver's
	   counters (cumulative for this source) every 2 s so any break can be placed in time. */
	for (int t = 0; t < 25; t++) {
		if (!sleep_ms(2000) || (get_status(src, &st) && strcmp(st.code, "LIVE") != 0))
			break;
		LOG("stats bursts t+%ds: rate=%lld buffered=%lld depth=%lld..%lld u=%+.1f ppm gaps=%lld starvations=%lld suspected=%lld tail_pads=%lld overruns=%lld timing_disc=%lld late_max_us=%lld",
		    2 * (t + 1), st.input_rate, st.buffered, st.depth_min, st.depth_max, st.correction_ppm, st.gaps,
		    st.starvations, st.suspected_starvations, st.tail_pads, st.overruns, st.timing_discontinuities,
		    st.late_max_us);
	}
	CHECK(wait_status(src, "WAIT", 50000, &st), "bursts publisher finished (got %s)", st.code);
	sleep_ms(1000);
	obs_output_stop(out);
	for (int t = 0; t < 100 && obs_output_active(out); t++)
		sleep_ms(50);
	obs_output_release(out);
	LOG("recorded=%s", path);
}

struct cycle_stats {
	int live, busy_timeouts;
	uint64_t worst_release_us, worst_live_ms;
};

static void one_cycle(int i, obs_scene_t *empty, struct cycle_stats *cs)
{
	char name[64];
	snprintf(name, sizeof(name), "SB cycle %d", i);
	obs_data_t *set = obs_data_create();
	obs_data_set_int(set, "route", 1);
	obs_source_t *src = obs_source_create_private("patient_zero_audio_v1", name, set);
	obs_data_release(set);
	if (!src)
		return;
	obs_scene_t *scene_a = obs_scene_create_private("SB cycle scene A");
	obs_scene_t *scene_b = obs_scene_create_private("SB cycle scene B");
	obs_scene_add(scene_a, src);
	const int variant = i % 5;
	if (variant == 1)
		obs_scene_add(scene_b, src); /* duplicate reference ("Add Existing") */
	obs_source_t *gain = NULL;
	if (variant == 2) {
		obs_data_t *fs = obs_data_create();
		obs_data_set_double(fs, "db", -3.0);
		gain = obs_source_create_private("gain_filter", "SB cycle gain", fs);
		obs_data_release(fs);
		obs_source_filter_add(src, gain);
	}
	const uint64_t t0 = os_gettime_ns();
	obs_set_output_source(8, obs_scene_get_source(scene_a)); /* activates */
	struct status st;
	if (wait_status(src, "LIVE", 3000, &st)) {
		cs->live++;
		const uint64_t ms = (os_gettime_ns() - t0) / 1000000;
		if (ms > cs->worst_live_ms)
			cs->worst_live_ms = ms;
	} else {
		cs->busy_timeouts++;
		obs_log(LOG_WARNING, "SBDRV cycle %d not LIVE within 3 s (status %s, busy polls %lld)", i, st.code,
			st.lease_busy);
	}
	sleep_ms(50 + (i * 37) % 250); /* removal lands at varied points of the submission cycle */
	if (variant == 1) {
		obs_set_output_source(8, obs_scene_get_source(scene_b)); /* still referenced: stays active */
		sleep_ms(60);
		obs_set_output_source(8, obs_scene_get_source(empty)); /* deactivates: must release */
		sleep_ms(60);
		obs_set_output_source(8, obs_scene_get_source(scene_a));
		sleep_ms(80);
	} else if (variant == 3) {
		obs_properties_t *p = obs_source_properties(src); /* property sheet open during output */
		obs_data_t *u = obs_data_create();
		obs_data_set_int(u, "route", 2); /* route change while active */
		obs_source_update(src, u);
		sleep_ms(40);
		obs_data_set_int(u, "route", 1);
		obs_source_update(src, u);
		obs_source_update(src, u); /* no effective change */
		obs_data_release(u);
		obs_properties_destroy(p);
		sleep_ms(40);
	} else if (variant == 4) {
		obs_set_output_source(8, obs_scene_get_source(empty)); /* hide (deactivate) then remove */
		sleep_ms(30);
	}
	/* Remove during submission. */
	const uint64_t r0 = os_gettime_ns();
	obs_set_output_source(8, NULL);
	if (gain) {
		obs_source_filter_remove(src, gain);
		obs_source_release(gain);
	}
	obs_scene_release(scene_a);
	obs_scene_release(scene_b);
	obs_source_remove(src);
	obs_source_release(src);
	const uint64_t us = (os_gettime_ns() - r0) / 1000;
	if (us > cs->worst_release_us)
		cs->worst_release_us = us;
}

static void phase_lifecycle(obs_source_t *scene_src)
{
	/* The scene source holds route A; move it to Off (releases the lease). */
	obs_data_t *u = obs_data_create();
	obs_data_set_int(u, "route", 0);
	obs_source_update(scene_src, u);
	struct status st;
	CHECK(wait_status(scene_src, "OFF", 3000, &st), "scene source set to Off (got %s)", st.code);
	LOG("want=lifecycle");
	sleep_ms(1500);
	obs_scene_t *empty = obs_scene_create_private("SB empty scene");
	struct cycle_stats cs = {0};
	struct res r10 = {0}, r100 = {0};
	for (int i = 0; i < 100 && !os_atomic_load_long(&g_stop); i++) {
		one_cycle(i, empty, &cs);
		if (i == 9) {
			sleep_ms(500);
			sample_res(&r10);
		}
	}
	sleep_ms(1000);
	sample_res(&r100);
	obs_scene_release(empty);
	CHECK(cs.live == 100, "100 create/activate/remove cycles reached LIVE (%d live, %d not)", cs.live,
	      cs.busy_timeouts);
	CHECK(cs.worst_release_us < 2000000, "removal returned within 2 s every time (worst %llu us)",
	      (unsigned long long)cs.worst_release_us);
	LOG("worst time to LIVE %llu ms", (unsigned long long)cs.worst_live_ms);
	const long long dk = (long long)r100.private_kb - (long long)r10.private_kb;
	const long dh = (long)r100.handles - (long)r10.handles;
	const long dt = (long)r100.threads - (long)r10.threads;
	CHECK(dh <= 20 && dt <= 2 && dk < 20 * 1024,
	      "no resource trend over cycles 10..100: private %+lld KiB, handles %+ld, threads %+ld", dk, dh, dt);
	/* Restore the scene source to A: it must reattach. */
	obs_data_set_int(u, "route", 1);
	obs_source_update(scene_src, u);
	obs_data_release(u);
	CHECK(wait_status(scene_src, "LIVE", 5000, &st), "scene source back on A and LIVE (got %s)", st.code);
}

static void phase_m4(obs_source_t *src, const char *dir)
{
	const char *take = getenv("SB_DRV_TAKE");
	const char *rec = getenv("SB_DRV_RECORD_MS");
	const int record_ms = rec ? atoi(rec) : 15000;
	struct status st;
	CHECK(wait_status(src, "LIVE", 30000, &st), "LIVE from the VST3 sender on route A (got %s)", st.code);
	if (strcmp(st.code, "LIVE") != 0)
		return;
	CHECK(st.route == 1, "source restored route A from the scene collection (route %lld)", st.route);
	/* T11 "allow both sides to connect": since M5 the converter's drift controller sheds the
	   priming overshoot (<= one tick) at up to 500 ppm during the first seconds. Let it settle on
	   the sender's real zeros before the clip (SB_DRV_SETTLE_MS, default 20 s). */
	const char *settle = getenv("SB_DRV_SETTLE_MS");
	const int settle_ms = settle ? atoi(settle) : 20000;
	if (settle_ms > 0 && !sleep_ms(settle_ms))
		return;
	get_status(src, &st);
	LOG("settled %d ms: u=%+.1f ppm buffered=%lld depth=%lld..%lld", settle_ms, st.correction_ppm, st.buffered,
	    st.depth_min, st.depth_max);
	char path[1024];
	snprintf(path, sizeof(path), "%s/t11-%s.wav", dir, take ? take : "take");
	obs_data_t *s = obs_data_create();
	obs_data_set_string(s, "url", path);
	obs_data_set_string(s, "format_name", "wav");
	obs_data_set_string(s, "audio_encoder", "pcm_s16le");
	obs_output_t *out = obs_output_create("ffmpeg_output", "SB T11 recorder", s, NULL);
	obs_data_release(s);
	CHECK(out != NULL, "recording output created");
	if (!out)
		return;
	obs_output_set_mixers(out, 0x1); /* exactly one recording track */
	const bool started = obs_output_start(out);
	CHECK(started, "recording to %s started", path);
	if (!started) {
		obs_output_release(out);
		return;
	}
	sleep_ms(500);
	struct status before;
	get_status(src, &before);
	LOG("want=play");
	sleep_ms(record_ms);
	struct status after;
	get_status(src, &after);
	obs_output_stop(out);
	for (int t = 0; t < 100 && obs_output_active(out); t++)
		sleep_ms(50);
	obs_output_release(out);
	CHECK(strcmp(after.code, "LIVE") == 0, "still LIVE at the end of the take (%s)", after.code);
	CHECK(after.gaps == before.gaps && after.starvations == before.starvations &&
		      after.attaches == before.attaches,
	      "no gap, starvation or reattach while recording (gaps +%lld, starvations +%lld, attaches +%lld)",
	      after.gaps - before.gaps, after.starvations - before.starvations, after.attaches - before.attaches);
	LOG("stats take: buffered=%lld gaps=%lld starvations=%lld late_p99_us=%lld late_max_us=%lld submit_max_us=%lld timing_disc=%lld",
	    after.buffered, after.gaps, after.starvations, after.late_p99_us, after.late_max_us, after.submit_max_us,
	    after.timing_discontinuities);
	LOG("recorded=%s", path);
}

/* ---- soak (docs/09 T20) ---------------------------------------------------------------- */
static unsigned long long filetime_100ns(FILETIME f)
{
	return ((unsigned long long)f.dwHighDateTime << 32) | f.dwLowDateTime;
}

static unsigned long long process_cpu_100ns(void)
{
	FILETIME c, e, k, u;
	if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u))
		return 0;
	return filetime_100ns(k) + filetime_100ns(u);
}

/* Synthetic, private graphics load: a full-canvas colour source whose colour changes on every
   sample tick. Never captures the user's screen, windows or devices. */
static obs_source_t *add_soak_canvas(void)
{
	obs_source_t *scene_src = obs_get_source_by_name("Scene");
	if (!scene_src)
		return NULL;
	obs_scene_t *scene = obs_scene_from_source(scene_src);
	struct obs_video_info ovi;
	obs_get_video_info(&ovi);
	obs_data_t *cs = obs_data_create();
	obs_data_set_int(cs, "width", ovi.base_width);
	obs_data_set_int(cs, "height", ovi.base_height);
	obs_data_set_int(cs, "color", 0xFF203040);
	obs_source_t *color = obs_source_create("color_source_v3", "SB soak canvas", cs, NULL);
	obs_data_release(cs);
	if (color && scene)
		obs_scene_add(scene, color);
	obs_source_release(scene_src);
	return color;
}

/* System stall probe (diagnostic only, never part of the product): a time-critical thread in
   this test process waits on a 1 ms high-resolution waitable timer and records how late each
   wake is. A late wake here means the whole machine stalled (DPC/ISR, power or scheduler),
   which separates environment stalls from receiver faults in the T20 trace. No global timer
   resolution change is made. */
static volatile long g_stall_run;
static volatile long g_stall_max_us; /* max wake lateness since the last sample */

static DWORD WINAPI stall_probe(LPVOID arg)
{
	(void)arg;
	SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
	HANDLE tm = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
	if (!tm)
		return 1;
	LARGE_INTEGER f, a, b;
	QueryPerformanceFrequency(&f);
	while (os_atomic_load_long(&g_stall_run)) {
		LARGE_INTEGER due;
		due.QuadPart = -10000; /* 1 ms relative */
		QueryPerformanceCounter(&a);
		if (!SetWaitableTimer(tm, &due, 0, NULL, NULL, FALSE))
			break;
		WaitForSingleObject(tm, INFINITE);
		QueryPerformanceCounter(&b);
		const long late = (long)(((b.QuadPart - a.QuadPart) * 1000000 / f.QuadPart) - 1000);
		long cur = os_atomic_load_long(&g_stall_max_us);
		while (late > cur && !os_atomic_compare_exchange_long(&g_stall_max_us, &cur, late))
			;
	}
	CloseHandle(tm);
	return 0;
}

static void phase_soak(obs_source_t *src, const char *dir)
{
	const char *dur = getenv("SB_DRV_SOAK_S");
	const long long soak_s = dur ? atoll(dur) : 7200;
	const char *tag = getenv("SB_DRV_TAKE");
	const bool encode = !getenv("SB_DRV_NO_ENCODE");
	struct status st;
	CHECK(wait_status(src, "LIVE", 60000, &st), "LIVE from the sender on route A (got %s)", st.code);
	if (strcmp(st.code, "LIVE") != 0)
		return;
	const char *settle = getenv("SB_DRV_SETTLE_MS");
	if (!sleep_ms(settle ? atoi(settle) : 20000)) /* priming and controller settling */
		return;

	struct obs_video_info ovi;
	obs_get_video_info(&ovi);
	LOG("soak video base=%ux%u output=%ux%u fps=%u/%u encode=%d seconds=%lld", ovi.base_width, ovi.base_height,
	    ovi.output_width, ovi.output_height, ovi.fps_num, ovi.fps_den, encode, soak_s);
	obs_source_t *canvas = add_soak_canvas();
	CHECK(canvas != NULL, "synthetic canvas source added");

	obs_encoder_t *venc = NULL, *aenc = NULL;
	obs_output_t *out = NULL;
	char path[1024];
	snprintf(path, sizeof(path), "%s/t20-%s.mkv", dir, tag ? tag : "soak");
	if (encode) {
		obs_data_t *vs = obs_data_create();
		obs_data_set_string(vs, "rate_control", "CBR");
		obs_data_set_int(vs, "bitrate", 6000);
		obs_data_set_int(vs, "keyint_sec", 2);
		obs_data_set_string(vs, "preset", "veryfast");
		venc = obs_video_encoder_create("obs_x264", "SB soak x264", vs, NULL);
		obs_data_release(vs);
		obs_data_t *as = obs_data_create();
		obs_data_set_int(as, "bitrate", 160);
		aenc = obs_audio_encoder_create("ffmpeg_aac", "SB soak aac", as, 0, NULL);
		obs_data_release(as);
		obs_data_t *os = obs_data_create();
		obs_data_set_string(os, "path", path);
		out = obs_output_create("ffmpeg_muxer", "SB soak recorder", os, NULL);
		obs_data_release(os);
		CHECK(venc && aenc && out, "x264/AAC encoders and MKV muxer created");
		if (!venc || !aenc || !out)
			goto done;
		obs_encoder_set_video(venc, obs_get_video());
		obs_encoder_set_audio(aenc, obs_get_audio());
		obs_output_set_video_encoder(out, venc);
		obs_output_set_audio_encoder(out, aenc, 0);
		const bool started = obs_output_start(out);
		CHECK(started, "encoded recording to %s started", path);
		if (!started)
			goto done;
	}

	char csv_path[1024];
	snprintf(csv_path, sizeof(csv_path), "%s/t20-%s.csv", dir, tag ? tag : "soak");
	FILE *csv = fopen(csv_path, "w");
	CHECK(csv != NULL, "per-second trace %s opened", csv_path);
	if (!csv)
		goto done;
	fprintf(csv, "t_s,code,buffered,depth_min,depth_max,correction_ppm,input_rate,gaps,starvations,overruns,"
		     "tail_pads,suspected_starvations,convert_faults,attaches,timing_disc,late_p99_us,late_max_us,"
		     "submit_max_us,audio_blocks,cpu_pct,private_kb,handles,threads,lagged_frames,total_frames,"
		     "output_dropped,output_total,stall_max_us\n");

	os_atomic_set_long(&g_stall_run, 1);
	HANDLE stall_th = CreateThread(NULL, 0, stall_probe, NULL, 0, NULL);
	long long stall_worst = 0, stall_20ms = 0, disc_with_stall = 0, prev_stall = 0;

	struct status base;
	get_status(src, &base);
	struct res r0;
	sample_res(&r0);
	SYSTEM_INFO si;
	GetSystemInfo(&si);
	unsigned long long cpu_prev = process_cpu_100ns();
	unsigned long long wall_prev = os_gettime_ns();
	const unsigned long long wall0 = wall_prev;
	const uint32_t lag0 = obs_get_lagged_frames(), tot0 = obs_get_total_frames();
	long long not_live = 0, worst_late = 0, worst_submit = 0;
	double cpu_max = 0, cpu_sum = 0;
	long long samples = 0;
	struct res rlast = r0;
	struct status last = base;
	for (long long t = 1; t <= soak_s; t++) {
		const unsigned long long target = wall0 + (unsigned long long)t * 1000000000ull;
		while (os_gettime_ns() < target)
			if (!sleep_ms(10))
				break;
		if (os_atomic_load_long(&g_stop))
			break;
		if (canvas) {
			obs_data_t *cs = obs_data_create();
			const uint32_t c = 0xFF000000u | (uint32_t)((t * 2654435761ull) & 0x00FFFFFFu);
			obs_data_set_int(cs, "color", c);
			obs_source_update(canvas, cs);
			obs_data_release(cs);
		}
		struct status s;
		get_status(src, &s);
		const long long stall_us = os_atomic_set_long(&g_stall_max_us, 0);
		if (stall_us > stall_worst)
			stall_worst = stall_us;
		if (stall_us >= 20000)
			stall_20ms++;
		if (s.timing_discontinuities != last.timing_discontinuities && (stall_us >= 20000 || prev_stall >= 20000))
			disc_with_stall += s.timing_discontinuities - last.timing_discontinuities;
		prev_stall = stall_us;
		struct res r;
		sample_res(&r);
		const unsigned long long cpu = process_cpu_100ns(), wall = os_gettime_ns();
		const double cpu_pct = wall > wall_prev ? 100.0 * (double)(cpu - cpu_prev) * 100.0 /
								  (double)(wall - wall_prev) / (double)si.dwNumberOfProcessors
							: 0.0;
		cpu_prev = cpu;
		wall_prev = wall;
		cpu_sum += cpu_pct;
		if (cpu_pct > cpu_max)
			cpu_max = cpu_pct;
		samples++;
		if (strcmp(s.code, "LIVE") != 0)
			not_live++;
		if (s.late_max_us > worst_late)
			worst_late = s.late_max_us;
		if (s.submit_max_us > worst_submit)
			worst_submit = s.submit_max_us;
		fprintf(csv, "%lld,%s,%lld,%lld,%lld,%.3f,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%lld,%.2f,%llu,%lu,%lu,%u,%u,%d,%d,%lld\n",
			t, s.code, s.buffered, s.depth_min, s.depth_max, s.correction_ppm, s.input_rate, s.gaps,
			s.starvations, s.overruns, s.tail_pads, s.suspected_starvations, s.convert_faults, s.attaches,
			s.timing_discontinuities, s.late_p99_us, s.late_max_us, s.submit_max_us, s.audio_blocks, cpu_pct,
			r.private_kb, r.handles, r.threads, obs_get_lagged_frames() - lag0, obs_get_total_frames() - tot0,
			out ? obs_output_get_frames_dropped(out) : 0, out ? obs_output_get_total_frames(out) : 0, stall_us);
		if (t % 10 == 0)
			fflush(csv);
		if (t % 600 == 0)
			LOG("soak t=%lld s code=%s buffered=%lld ppm=%+.1f gaps=%lld starv=%lld overruns=%lld disc=%lld cpu=%.1f%% private_kb=%llu handles=%lu",
			    t, s.code, s.buffered, s.correction_ppm, s.gaps - base.gaps, s.starvations - base.starvations,
			    s.overruns - base.overruns, s.timing_discontinuities - base.timing_discontinuities, cpu_pct,
			    r.private_kb, r.handles);
		last = s;
		rlast = r;
	}
	fclose(csv);
	os_atomic_set_long(&g_stall_run, 0);
	if (stall_th) {
		WaitForSingleObject(stall_th, 2000);
		CloseHandle(stall_th);
	}
	LOG("soak stall probe: worst wake lateness %lld us, seconds with a stall >= 20 ms: %lld, discontinuities in or right after such a second: %lld of %lld",
	    stall_worst, stall_20ms, disc_with_stall, last.timing_discontinuities - base.timing_discontinuities);
	if (out) {
		obs_output_stop(out);
		for (int t = 0; t < 200 && obs_output_active(out); t++)
			os_sleep_ms(50);
	}
	const double hours = (double)samples / 3600.0;
	CHECK(samples >= soak_s, "soak ran %lld of %lld s", samples, soak_s);
	CHECK(not_live == 0, "LIVE at every one-second sample (%lld not LIVE)", not_live);
	CHECK(last.gaps == base.gaps && last.starvations == base.starvations && last.overruns == base.overruns &&
		      last.suspected_starvations == base.suspected_starvations && last.convert_faults == base.convert_faults &&
		      last.attaches == base.attaches && last.tail_pads == base.tail_pads,
	      "after priming: gaps +%lld, starvations +%lld, overruns +%lld, suspected +%lld, convert faults +%lld, attaches +%lld, tail pads +%lld",
	      last.gaps - base.gaps, last.starvations - base.starvations, last.overruns - base.overruns,
	      last.suspected_starvations - base.suspected_starvations, last.convert_faults - base.convert_faults,
	      last.attaches - base.attaches, last.tail_pads - base.tail_pads);
	CHECK(last.timing_discontinuities == base.timing_discontinuities,
	      "no timing discontinuity (hard re-anchor) after priming: +%lld (%.2f per hour)",
	      last.timing_discontinuities - base.timing_discontinuities,
	      hours > 0 ? (double)(last.timing_discontinuities - base.timing_discontinuities) / hours : 0.0);
	LOG("soak summary samples=%lld hours=%.3f depth=%lld..%lld ppm_last=%+.2f late_max_us=%lld submit_max_us=%lld cpu_avg=%.1f%% cpu_max=%.1f%% private_kb %llu->%llu handles %lu->%lu threads %lu->%lu lagged=%u/%u dropped=%d/%d",
	    samples, hours, last.depth_min, last.depth_max, last.correction_ppm, worst_late, worst_submit,
	    samples ? cpu_sum / (double)samples : 0.0, cpu_max, r0.private_kb, rlast.private_kb, r0.handles,
	    rlast.handles, r0.threads, rlast.threads, obs_get_lagged_frames() - lag0, obs_get_total_frames() - tot0,
	    out ? obs_output_get_frames_dropped(out) : 0, out ? obs_output_get_total_frames(out) : 0);
	if (out)
		LOG("recorded=%s", path);
done:
	if (out)
		obs_output_release(out);
	if (venc)
		obs_encoder_release(venc);
	if (aenc)
		obs_encoder_release(aenc);
	if (canvas) {
		obs_source_remove(canvas);
		obs_source_release(canvas);
	}
}

static void *driver_thread(void *arg)
{
	UNUSED_PARAMETER(arg);
	os_set_thread_name("sb-m3a-driver");
	const char *dir = getenv("SB_DRV_OUT");
	if (!dir || !*dir) {
		obs_log(LOG_WARNING, "SBDRV FAIL SB_DRV_OUT not set");
		LOG("RESULT=FAIL");
		return NULL;
	}
	obs_source_t *src = find_scene_source();
	if (!src) {
		obs_log(LOG_WARNING, "SBDRV FAIL scene source '" SRC_NAME "' not found");
		LOG("RESULT=FAIL");
		return NULL;
	}
	LOG("found source '%s' id=%s flags=0x%x mixers=0x%x active=%d", SRC_NAME, obs_source_get_id(src),
	    obs_source_get_output_flags(src), obs_source_get_audio_mixers(src), obs_source_active(src));
	struct obs_audio_info oai;
	const char *want_hz = getenv("SB_DRV_MIX_HZ");
	const long long want = want_hz ? atoll(want_hz) : 48000;
	const bool have = obs_get_audio_info(&oai);
	if (have)
		g_hz = oai.samples_per_sec;
	CHECK(have && (long long)oai.samples_per_sec == want && oai.speakers == SPEAKERS_STEREO,
	      "host mix is %lld Hz stereo (requested %lld)", have ? (long long)oai.samples_per_sec : 0ll, want);
	CHECK(obs_source_get_output_flags(src) == (OBS_SOURCE_AUDIO | OBS_SOURCE_DO_NOT_DUPLICATE),
	      "flags AUDIO|DO_NOT_DUPLICATE");
	CHECK(obs_source_active(src), "scene source is active in the program scene");

	audio_output_connect(obs_get_audio(), 0, NULL, mix_cb, &g_mix);
	audio_output_connect(obs_get_audio(), 1, NULL, mix_cb, &g_mix);
	obs_source_add_audio_capture_callback(src, capture_cb, &g_cap);

	const char *mode = getenv("SB_DRV_MODE");
	if (mode && strcmp(mode, "m4") == 0) {
		if (!os_atomic_load_long(&g_stop))
			phase_m4(src, dir);
	} else if (mode && strcmp(mode, "soak") == 0) {
		if (!os_atomic_load_long(&g_stop))
			phase_soak(src, dir);
	} else {
		if (!os_atomic_load_long(&g_stop))
			phase_content(src);
		if (!os_atomic_load_long(&g_stop))
			phase_record(src, dir);
		if (!os_atomic_load_long(&g_stop))
			phase_lifecycle(src);
	}

	obs_source_remove_audio_capture_callback(src, capture_cb, &g_cap);
	audio_output_disconnect(obs_get_audio(), 0, mix_cb, &g_mix);
	audio_output_disconnect(obs_get_audio(), 1, mix_cb, &g_mix);
	obs_source_release(src);
	LOG("failures=%d", g_failures);
	LOG("RESULT=%s", g_failures == 0 && !os_atomic_load_long(&g_stop) ? "PASS" : "FAIL");
	LOG("want=close");
	return NULL;
}

bool obs_module_load(void)
{
	InitializeCriticalSection(&g_cap.cs);
	LOG("driver loaded (test only)");
	return true;
}

void obs_module_post_load(void)
{
	if (pthread_create(&g_thread, NULL, driver_thread, NULL) == 0)
		g_thread_started = true;
}

void obs_module_unload(void)
{
	os_atomic_set_long(&g_stop, 1);
	if (g_thread_started)
		pthread_join(g_thread, NULL);
	DeleteCriticalSection(&g_cap.cs);
	LOG("driver unloaded");
}
