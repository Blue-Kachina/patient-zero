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
#define CAP_FRAMES (48000 * 3)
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

/* Flat-top-windowed amplitude of one frequency (48 kHz output) in dB relative to 0.1 (-20 dBFS).
   Flat-top keeps the level exact while drift correction shifts the tone by a fraction of a bin. */
static double tone_db(const float *x, long long n, double hz)
{
	double re = 0, im = 0, ws = 0;
	for (long long i = 0; i < n; i++) {
		const double t = 2 * M_PI * (double)i / (double)(n - 1);
		const double w = 0.21557895 - 0.41663158 * cos(t) + 0.277263158 * cos(2 * t) - 0.083578947 * cos(3 * t) +
				 0.006947368 * cos(4 * t);
		const double ph = 2 * M_PI * hz * (double)i / 48000.0;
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
	if (g_cap.frames >= 48000) {
		t.l997 = tone_db(g_cap.l + 24000, 12000, 997.0);
		t.r1499 = tone_db(g_cap.r + 24000, 12000, 1499.0);
		t.l1499 = tone_db(g_cap.l + 24000, 12000, 1499.0) - t.l997;
		t.r997 = tone_db(g_cap.r + 24000, 12000, 997.0) - t.r1499;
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
	CHECK(t.frames > 2 * 48000 && fabs(t.l997) <= 0.5 && fabs(t.r1499) <= 0.5,
	      "%d Hz sender: source carries L 997 Hz %+.3f dB, R 1499 Hz %+.3f dB re -20 dBFS (%lld frames)", rate,
	      t.l997, t.r1499, t.frames);
	CHECK(t.l1499 < -60.0 && t.r997 < -60.0, "%d Hz sender: no swap, other tone %.1f / %.1f dBc", rate, t.l1499,
	      t.r997);
	CHECK(t.worst_zero_run < 48 && nonmono == 0,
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
	CHECK(g_mix.frames[0] > 48000 && g_mix.nonzero[0] == 0,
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
	CHECK(obs_get_audio_info(&oai) && oai.samples_per_sec == 48000 && oai.speakers == SPEAKERS_STEREO,
	      "host mix is 48 kHz stereo");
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
