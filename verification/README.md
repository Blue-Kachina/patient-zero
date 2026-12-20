# Verification kit

[Start](../README.md) / [Protocol](../docs/03-protocol.md) / [Acceptance tests](../docs/09-verification.md)

These small Python 3.10+ programs are executable examples of the requirements. They only use the standard library unless an actual external sample-rate converter is requested. Run commands from the project root with assertions enabled. Do not use Python's optimization flags. Audio is generated to a file. Nothing connects to a microphone, sound card, network or running DAW.

## Quick checks

```powershell
python verification/protocol_vectors.py
python verification/clock_model.py --full
New-Item -ItemType Directory -Force out/checks | Out-Null
python verification/audio_check.py generate out/checks/test.wav
python verification/audio_check.py check out/checks/test.wav
```

The WAV generator refuses to overwrite files. Choose a fresh output name on rerun. Windows users with the launcher can substitute `py -3` for `python`. Redirect results to your own directory for comparison. Keep the bundled baselines unchanged.

### 1 · Binary interoperability

[protocol_vectors.py](protocol_vectors.py) constructs a fixed snapshot in memory, mutates it and checks against [wrap.bin](vectors/wrap.bin) and [cases.json](vectors/cases.json). Run without arguments for verification. The `--write` option deliberately replaces both fixtures and should only be used for a reviewed revision. Do not bind the implementation tests to the Python generator. Read the frozen bytes directly.

- Load the snapshot with a simulated 10,000,000 Hz QPC, now = 123459999, route A. The fixture represents **an already attached reader**. Bypass the normal discard-on-attach rule for this offline parser test. The first live production action after opening a new reader is still to skip old records.
- Reader cursor 255 and writer cursor 257 span the end of a ring. The two records contain three and two frames. Confirm all ten samples against the manifest, flags, sequence, frame index and all fixed metadata. Also verify the state hex string in [04](../docs/04-vst3.md).
- Every mutation starts from the original. Offset null means unchanged. Offset −1 removes the last byte. Otherwise write the given unsigned value at the given byte offset with the supplied width in little endian. Verify the resulting SHA-256, then the expected result. The strict snapshot decoder reports a run mismatch as `record`. At runtime, older valid runs may be skipped on a transition. `gap` calls for recovery rather than permanent incompatibility.
- The snapshot inspector is intentionally narrow. It verifies example bytes, not production validation, timing, liveness, access control or concurrency. Include additional hostile and race tests from [09](../docs/09-verification.md).

### 2 · Asynchronous sample clock

[clock_model.py](clock_model.py) models the receiver depth measured just before each 480-frame tick. It quantizes input visibility to whole producer blocks and varies each observation by −2.5 to +1.5 ms using a fixed seed. Positive drift means a faster producer. The default mode accumulates ideal fractional output counts. The negative control always runs in the ideal model. Full mode tests three source rates, four block sizes and five clock offsets. Run with `--seconds 120` through `--seconds 3600`. A disabled-feedback control is included and is **expected** to run dry.

To call real libsamplerate through ctypes use a trusted x64 DLL matching the Python runtime. It is optional and not included. The deployed OBS plug-in can statically link the same version. On a system with libsamplerate installed, `auto` asks the OS library finder. A full native run processes two hours of synthetic audio offline. Runtime depends on the computer.

```powershell
# Set SB_SRC_DLL to the full path of a trusted libsamplerate DLL.
python verification/clock_model.py --native "$env:SB_SRC_DLL" --seconds 120 --full
python verification/tail_probe.py --native "$env:SB_SRC_DLL"
```

Do not use a command with an empty environment variable. A genuine native run prints the library version in the `engine` field. This model groups arrived frames by output tick and checks generated counts. It does not test Windows waits, event-driven recovery, inter-process memory or music quality. For a C++ comparison replay the exact input schedule or use the same invariants. C++ RNG sequences may differ even with the same seed.

### 3 · End of a short sound

[tail_probe.py](tail_probe.py) places a left-channel impulse in the final sample of runs of 1, 64, 512 and 2048 frames at each input rate. It adds 5 ms of zeros, then observes a further 20 ms. It checks peak retention, silent right channel and residual energy after the first padding interval. A positive result supports a bounded drain policy at nominal ratios. It cannot establish how a DAW suspends or resumes the effect.

### 4 · Captured audio

[audio_check.py](audio_check.py) generates a 12 s, 48 kHz PCM16 WAV with independent stereo tones and a half-second envelope each second. The checker accepts up to 60 seconds of decoded stereo PCM16 at 48 kHz. It finds burst starts to about 1 ms and measures each channel at both frequencies with a Hann window in a 200 ms interior interval. Use on a unity-gain test recording with no other audio. Extraction steps and tolerances are in [09](../docs/09-verification.md). This checker does not measure absolute latency, constant polarity inversion, long-run drift or total harmonic distortion.

## Observed reference results

Executed on Linux x64 using Python 3.12.16. The C++ cross-check used GCC 14.2.0. The encode/decode control used FFmpeg 7.1.6.

| Run | Observed result |
|---|---|
| Protocol snapshot | 12 expected outcomes passed. An independent scratch C++20 reader confirmed field offsets, wrap and all five stereo frames. |
| [Ideal model](model-results.json), 180 s/case | 60/60 passed. Pre-pop depth ranged 1,419–2,466 frames. Largest absolute last-30-second mean correction error was 3.33 ppm. |
| [Native converter](src-results.json), 120 s/case | 60/60 passed with libsamplerate 0.2.2. Pre-pop depth ranged 1,419–2,428 frames. Largest absolute last-30-second mean correction error was 6.95 ppm. |
| Negative control | Ideal model at 48 kHz, 128-frame blocks, −250 ppm and feedback off reached 448 frames before the next 480-frame pull. Expected starvation detected. |
| [Native tail probe](tail-results.json) | 12/12 passed. All measured energy appeared before the end of the first 5 ms pad, including the one-frame input cases. |
| WAV positive control | Twelve markers, zero relative timing error, both tones measured at −20.0 dBFS. |
| AAC/MKV control | After a 192 kbps AAC encode/decode the checker passed with zero relative timing error. Measured levels ranged from −20.012 to −19.999 dBFS. |
| Negative audio control | Deliberately swapped L/R failed, as intended. |

These are reference results, not plug-in performance or compatibility results. Keep host observations in [records](../records/progress.md).
