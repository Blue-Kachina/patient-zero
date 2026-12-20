# 03 · SBIPC 1.1 local audio contract

[Architecture](02-architecture.md) / [Fixtures](../verification/README.md) / [Win32 references W1–W7](11-evidence.md)

This chapter is normative for both binaries. The private queue can use ordinary C++ types. The mapped representation is a fixed little-endian byte layout for Windows x64. A **frame** is one simultaneous pair of stereo samples. A **record** holds 1–512 frames. A **run** identifies a continuous publishing mode within a mapping. A **generation** identifies a fresh mapping instance.

## Names, isolation and arbitration

Use the token's logon SID from the group marked `SE_GROUP_LOGON_ID`. Convert it to canonical SID text. Derive the following fixed names using the decimal bus number 1–8 without padding. Route A is 1, H is 8 and zero never opens IPC.

```text
Local\PatientZero.v1.<logonSID>.<bus>.Writer
Local\PatientZero.v1.<logonSID>.<bus>.Reader
Local\PatientZero.v1.<logonSID>.<bus>.Audio
```

Use explicit protected DACLs granting only the logon SID the needed object rights. A simple initial policy allows that SID full access to these three dedicated objects only. For example, build a protected DACL from `D:P(A;;GA;;;<logonSID>)` with the validated token SID substituted. Use non-inheritable handles, regular cached memory, no executable rights on views, no Global prefix. Fail closed on SID/ACL initialization error. Test under matching non-elevated accounts. Handle access denial separately from absence. This provides logon isolation. Processes with the same logon can spoof a route or interfere with memory. Treat metadata as untrusted even after validation. Exclude hostile same-account confidentiality and authentication from product claims.

Create each role's mutex with initial ownership false. On its dedicated worker call `WaitForSingleObject(handle,0)` once. `WAIT_OBJECT_0` grants ownership. `WAIT_ABANDONED` also grants ownership and requires full revalidation. A timeout means busy. Handle failure separately. Release exactly once from the acquiring thread. Do not repeatedly acquire an owned Windows mutex, which supports recursion.

### Writer lifetime

1. Hold the writer lease. Call `CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, 1069056, name)`. Inspect last error immediately. On `ERROR_ALREADY_EXISTS` close the returned handle without mapping or modifying it. An old OBS view may be keeping a dead writer's bytes alive.
2. While holding the writer lease, retry stale-name creation every 100 ms, always interruptibly. Show **Waiting for previous reader** after 2 seconds. Never forcibly reuse the old view. On cancellation finish retirement. This is distinct from the writer-lease collision in [02](02-architecture.md).
3. Map the exact extent with read/write access. Fresh pagefile-backed bytes start at zero. Leave the lifecycle word zero until ready. Initialize all other fields, generate a fresh opaque 16-byte nonzero ID, set QPC frequency, run, mode and heartbeat. Publish ready with an interlocked store last. No blanket memset touching atomic words after the name is exposed.
4. Update heartbeat at least every 100 ms during normal operation, also when input is idle or the queue is full. On retirement publish closing first. Stop writes, unmap, close mapping and release writer lease in that order.

### Reader lifetime

Acquire the reader lease before touching the read cursor. `OpenFileMappingW` with read/write rights, map the exact known extent, and reject a shorter mapping. Never compute a mapped extent from peer fields. Accept only a ready, fresh, compatible mapping. Read immutable metadata into a private copy after acquiring ready. Recheck lifecycle after validation. Hold no view of a failed, initializing, closing or stale mapping while backing off. Release the lease on deactivation, route change or destruction.

Snapshot the published cursor W. Check R ≤ W and W−R ≤ 256 before discarding. **On every new attachment** publish R = W. This intentional skip avoids playing old data. For an abandoned reader use the same attach path. A cached generation is never a reliable liveness test. On first acceptance remember an attachment QPC cutoff. Skip any later-committed private record stamped before that cutoff, so a worker backlog cannot replay audio from before attachment. After 750 ms without a valid heartbeat, release the view and retry. Allow a small future skew from sampling the clock before reading a heartbeat by sampling QPC again after the read. Reject persistent future stamps. The live reader never resets W.

## Mapping layout

4096 bytes of header plus 256 records × 4160 bytes = **1,069,056 bytes**. All offsets in decimal bytes. Integers unsigned unless stated. Fixed width. Use explicit offsets and `memcpy` for ordinary fields. Atomic words have dedicated aligned storage. Never overlay a packed C++ struct on the mapping. Reserved bytes start zero. Writers keep them zero and readers ignore them. Revision 1.1 ([R6](01-product.md#decision-log--revisions), [12](12-transport-follow.md#protocol-11)) gives meaning to bytes 88–103 only. A 1.0 writer leaves them zero, so a 1.1 reader reads its transport as unknown.

| Offset | Width | Type / value | Writer |
|---:|---:|---|---|
| 0 | 8 | ASCII `SBPCM001`, no NUL | Init only |
| 8 | 2 | major = 1 | Init |
| 10 | 2 | minor: writers write 1; readers accept 0 (1.0) and 1 | Init |
| 12 | 4 | header bytes = 4096 | Init |
| 16 | 4 | record stride = 4160 | Init |
| 20 | 4 | capacity = 256 | Init |
| 24 | 4 | integer input Hz, 44100 / 48000 / 96000 | Init |
| 28 | 2 | channels = 2 | Init |
| 30 | 2 | sample encoding = 1, interleaved IEEE 754 binary32, L then R | Init |
| 32 | 4 | numeric route, must match selected name | Init |
| 36 | 4 | nonzero publisher PID, diagnostic only | Init |
| 40 | 16 | opaque generation bytes, nonzero, byte order preserved | Init |
| 56 | 8 | QPC ticks per second, must equal local frequency | Init |
| 64 | 8 | lifecycle 0 initializing, 1 ready, 2 closing | Publisher |
| 72 | 8 | heartbeat in raw QPC ticks | Publisher |
| 80 | 8 | run word, low 56 bits nonzero monotonically increasing run ID, high byte mode | Publisher |
| 88 | 8 | 1.1 transport word (advisory): bit 0 known, bit 1 playing, bits 2–7 zero, bits 8–63 transition count from 0 per generation. Ignored when minor = 0 | Publisher |
| 96 | 8 | 1.1 transport QPC: raw QPC of the last realtime `process` call that refreshed the word, 0 = never | Publisher |
| 104–127 | 24 | reserved | — |
| 128 | 8 | W, next record sequence to commit, initially 0 | Publisher |
| 136–191 | 56 | reserved | — |
| 192 | 8 | R, next record sequence to consume, initially 0 | Reader only |
| 200–255 | 56 | reserved | — |
| 256 | 8 | private capture queue drops, cumulative frames | Publisher |
| 264 | 8 | full mapping drops, cumulative frames | Publisher |
| 272 | 8 | discarded stale private frames | Publisher |
| 280–4095 | 3816 | reserved | — |

Modes are 0 eligible, 1 waiting/stopped, 2 bypass, 3 prefetch, 4 offline. Zero run ID, unknown mode, format or version rejects the view. A run change publishes a new word before writing new records. The worker can increment its own wire run ID on each observed publisher-token transition. Never wrap live counters. Retire and create a new generation first. Counters describe this generation. Off means there is no publisher mapping.

### Record at `4096 + (sequence % 256) * 4160`

| Offset | Width | Value |
|---:|---:|---|
| 0 | 8 | Exact sequence, starts at 0, increases by 1 per committed record |
| 8 | 8 | Run word copied from header, mode must be 0 |
| 16 | 8 | First input frame index in this run. Includes dropped frames. |
| 24 | 8 | QPC ticks at the start of the Cubase callback. Pieces of one callback share this stamp. |
| 32 | 4 | Frame count N, 1–512 |
| 36 | 4 | Flags, must be 0 |
| 40 | 24 | Reserved |
| 64 | 4096 | First 8 × N bytes contain interleaved float32 pairs. Zero unused tail when publishing. |

Samples may exceed unity. Convert finite double values to finite float where representable. Replace unrepresentable or non-finite values with zero on the capture copy and count them. Apply the same finite check in the reader before conversion. No change to DAW samples.

## Publication algorithm

Every access to a mutable header word, including the inspector's reads, uses aligned Win32 `InterlockedExchange64` for stores and `InterlockedCompareExchange64(p,0,0)` for loads. These require writable views even for a diagnostic observer. Use Windows LONG64 storage with explicit bit-preserving conversions to unsigned arithmetic. Atomicity without ordering is inadequate. Keep all mutable words aligned to eight. Assert x64 pointers, four-byte IEEE floats, local atomic lock freedom and every computed extent. No process-shared STL atomics or cross-process `WaitOnAddress`.

```text
publish(record)                           consume_one()
  w = local writer cursor                   r = local reader cursor
  r = load(R)                               w = load(W)
  reject r>w or w-r>256                     reject r>w or w-r>256
  if w-r==256: count loss and drop          if w==r: return empty
  fill slot[w % 256] completely             copy exactly 4160 bytes into private scratch
  store(W, w+1)                             store(R, r+1)
  advance local w                           advance local r
                                            validate private copy, then use it
```

The writer cannot reuse a slot until the consumer has copied it and released R. The consumer cannot read an unpublished slot. No side advances the other cursor. No pointer survives release of its slot. A writer dying halfway through a record leaves W unchanged. On consumer death the replacement skips to live. The observer samples R, W and R again before interpreting a distance and retries a racing snapshot only a bounded number of times.

**Run transition race.** Check the header run before and after copying. If it changed, reload the current run and clear old conversion history. Skip old records, keeping a copied record only when it belongs to the current eligible run. A mixed queue across a transition is legal. Do not jump to W on every run change, which could discard a fresh attack. Recheck mode and local selection before final submission. Suppressed modes consume/discard old records and produce silence.

**Gap versus corruption.** A forward break in first-frame index, a stale slot (>100 ms) or changed run breaks conversion continuity. Reset once and re-prime from the next fresh span, retaining a valid first post-gap record. The initial accepted index can be nonzero. Wrong sequence, reversed index in one run, impossible cursor distance, unsupported flags, impossible size or integer overflow means fault and detach. Check addition before computing next frame. A running sender can fill the ring when no reader is present. Treat its initial drop count as the baseline on connection and report subsequent deltas separately. Compare QPC deltas with integer quotient/remainder or sufficiently wide arithmetic.

## Compatibility

Both sides reject unknown minor and major versions. Readers accept minor 0 and 1; a 1.0 reader rejects a 1.1 writer and shows VERSION, so install the pair together. A malformed transport word (bits 2–7 set, playing without known, a count going backwards in one generation, or a QPC in the future beyond the 20 ms skew) reads as unknown and is counted; it never detaches the audio. A breaking change gets a new namespace, magic, decoder and fixtures. A missing older namespace looks like a missing sender. Include protocol version in both version displays. Keep route and plug-in identity independent of protocol version. The [offline vectors](../verification/vectors/cases.json) describe a synthetic connected snapshot, including slot wrap. They are not live mappings to attach to.
