<p align="center">
  <img src="docs/t6-header.svg" width="100%" alt="Black Ops II · T6 PC decompilation · Microsoft Store x64">
</p>

<p align="center">
  <a href="#enhanced-build"><b>Enhancements</b></a> ·
  <a href="#renderers"><b>Rendering</b></a> ·
  <a href="#simd-and-cpu-performance"><b>CPU &amp; SIMD</b></a> ·
  <a href="#patch-catalog"><b>All patches</b></a> ·
  <a href="#security"><b>Security</b></a> ·
  <a href="#performance"><b>Performance</b></a> ·
  <a href="#roadmap"><b>Roadmap</b></a> ·
  <a href="#build-and-test"><b>Build</b></a> ·
  <a href="STATUS.md"><b>Progress</b></a>
</p>

We're reconstructing **Call of Duty: Black Ops II** in C++ and using that work to improve how it plays on modern PCs.
The project targets the **[Microsoft Store 1.1.8.0 release](docs/store-build.md)**. Multiplayer, Zombies and the campaign run
with the enhanced DLLs today. **Three graphics backends are implemented: native Vulkan, native Direct3D 12 and Direct3D 11.**
All three can be packaged together for each game mode, selected at startup without renderer-dispatch overhead in hot paths.
Multiplayer and Zombies default to DX11; the campaign defaults to Vulkan. Implementation, Wine/WARP tests and native
Windows gameplay validation are different milestones.

<p align="center">
  <b>3 renderers</b> · <b>3 game modes</b> · <b>AVX2 runtime</b> · <b>HDR10 output</b> · <b>206 recorded patches</b>
</p>

| Build | What it does |
| --- | --- |
| [**Faithful**](src/) | Reproduces the original game, quirks included. We run the same inputs through the original and reconstructed functions to check that they agree. |
| [**Enhanced**](enhanced/) | Replaces selected functions with fixes and new features. See each [patch record](records/patches.tsv) and its [tests](tests/enhanced/). |

Both builds still rely on the original executable for functions we haven't reconstructed. You'll need your own game files.

> [!WARNING]
> **Play locally with people you trust and avoid untrusted Theater files.** The [security review](docs/security.md) and
> [issue log](records/bugs.tsv) document fixes and remaining risks; the enhanced build is not a guarantee of safety.

**Highlights** · [GPU-driven rendering](#geometry-draw-submission-and-shader-work) ·
[Exact-time motion](#high-frame-rates-simulation-and-exact-motion) · [WASAPI audio](#audio-over-wasapi) ·
[SIMD benchmark](#measured-cpu-cost-of-model-lighting) · [Development measurements](#measured-submission-and-loading-improvements) ·
[Reconstruction beyond gameplay](#beyond-gameplay)

## Enhanced build

| Feature | Stock | Enhanced |
| --- | --- | --- |
| Mouse input | Windows cursor movement, affected by pointer speed and screen edges | Dedicated raw-input thread, no smoothing or acceleration, and `m_sens` in MW2019 units |
| Frame limits | Max FPS menu stops at 120. Menus and loading screens have fixed limits. | Up to 1,000 or Unlimited in the menu, separate menu/loading limits, plus opt-in rendering above 1,000 FPS |
| Display | Windows can pick a lower refresh rate in fullscreen | Native resolution by default, selectable exclusive fullscreen refresh and per-monitor DPI handling |
| Rendering | Direct3D 11 | Selectable native [Vulkan](docs/vulkan-renderer.md), [Direct3D 12](docs/d3d12-renderer.md) or enhanced DX11 |
| Graphics quality | Original 720p-oriented LOD, limited anisotropic filtering and texture heuristics | Resolution-aware LOD, 16× anisotropic filtering at Medium/High, full-size automatic textures, resolution-aware HUD and fonts |
| HDR | SDR output | Optional [HDR10](docs/hdr.md) on all three backends; preserves the original colour grading while restoring highlight range |
| Latency | Original timing and render queue | Precise QPC deadlines, one CPU frame in flight by default, late input, late latch on explicit APIs and [low-latency modes](docs/low-latency.md) |
| CPU and GPU work | Original CPU skinning and per-surface draws | AVX2 hot paths, Vulkan/DX12 GPU skinning, static-model and indirect draw batching |
| Animation and timing | Millisecond frame clock | Fixed-step MP/ZM movement, exact weapon timing, fractional-frame visual interpolation, opt-in submillisecond rendering |
| Audio | XAudio2 game output and DirectSound voice | Low-latency WASAPI, rewritten 64-frame mixer, AVX2 multichannel output and Opus voice |
| Multiplayer and Zombies | Original platform services | Local profiles and lobbies, optional independent online server, extended Zombies map and player support |
| View and settings | Restricted FOV controls | Persistent FOV and scale settings, extra menu controls and a developer console with history and autocomplete |
| Internet command sends | 33 ms minimum interval | 8 ms minimum interval, with protection for quick key taps |
| Host snapshots | 20 per second | Configurable from 20 to 125 per second. The default is 20. |

**Local play.** Open Multiplayer's Custom Games lobby with `--custom-games` or use the Zombies menu.
Each mode keeps its own settings. Your offline name appears in the lobby, on the player card and on the scoreboard.
The [local service](docs/enhanced-build.md#local-demonware-service) saves profile files under
`save\demonware\` across restarts. See the [runtime guide](docs/enhanced-build.md#installing) for installation and removal.

**Snapshot rate and simulation rate are separate.** At `sv_snapshotRate 125`, use `sv_network_fps 200` before the
host starts. The host can send extra updates between game frames. A map
started above 20 runs its whole game at 100 Hz. This is separate from the client rendering rate. The [timing notes](docs/tick-rate.md) explain what the engine ties to a 50 ms frame.

## Renderers

Build the combined package with `--all-renderers`. In **Settings > Graphics > Renderer**, choose a backend and restart.
The loader selects the appropriate precompiled implementation before gameplay; each renderer has its own code and
the other implementations never enter its hot paths. A failed startup can select another backend on the next launch
(P0191, P0228). See the [runtime guide](docs/enhanced-build.md#renderers-one-dll-chosen-in-the-menu-p0191).

| Capability | Direct3D 11 | Native Vulkan | Native Direct3D 12 |
| --- | --- | --- | --- |
| MP / Zombies / Campaign | Implemented | Implemented | Implemented |
| Default in combined package | MP / Zombies | Campaign | Selectable |
| Shader execution | Original D3D shaders | DXBC → SPIR-V | Original DXBC; optional SM5.1 record-indexed rewrite |
| Presentation | DXGI flip/tearing where supported; exclusive mode differs | Vulkan swapchain | Native DXGI flip, tearing, exclusive fullscreen |
| HDR10 | Optional | Optional | Optional |
| Late latch | — | CPU or GPU | CPU |
| Low-latency modes | DXGI queue control | Built-in, Reflex, Anti-Lag 2 | Built-in, Reflex, Anti-Lag 2, XeLL |
| Compute skinning and shared geometry | CPU skinning | Yes | Yes |
| GPU-driven material records and indirect draws | — | Descriptor indexing | Descriptor heap indexing / ExecuteIndirect |
| Pipeline warm-up | — | Pipeline reuse | Map-specific background warm-up on repeat loads |

The native Vulkan path is not a DX11 translation layer. DX12 owns its device, resources, command lists, pipelines,
draw calls and swapchain; it shares engine-facing code with Vulkan at compile time rather than presenting a Vulkan frame
through DXGI. Driver capability checks and fallback paths are documented in the renderer guides.

### Presentation, HDR and latency

- [**Low-latency modes**](docs/low-latency.md) (P0166, P0195): NVIDIA Reflex and AMD Anti-Lag 2 on Vulkan/DX12 where supported;
  Intel XeLL on DX12 only; automatic or built-in pacing on other GPUs. Vendor driver integrations still need real-device validation.
- [**Late latch**](docs/late-latch.md) (P0165): update the camera using mouse movement received after the frame's initial input
  sample, as late as submission (CPU) or the GPU reaches the scene (Vulkan GPU mode). DX12 uses CPU latching.
- [**HDR10**](docs/hdr.md) (P0194): 16-bit scene data and FP16 composition, original colour grading, Rec.2020/PQ 10-bit output,
  adjustable paper white and peak brightness. Off by default. Native HDR-display validation is outstanding.
- **Frame pacing** (P0005–P0009): high-resolution deadlines, short hybrid spin/wait, optional busy-wait comparison,
  late input sampling and bounded render overlap. `r_renderOverlap 0` remains the low-latency default.
- **Exact-time motion** (P0237): fractional-millisecond visual timing without changing the server's integer clock;
  animation, snapshot interpolation and MP/ZM predicted movement, kick and weapon pose. Particles and some campaign
  effects still use whole milliseconds. `cg_exactTime 0` restores the old timing for comparison.

### Geometry, draw submission and shader work

Both explicit renderers (Vulkan and DX12) have moved beyond per-object command submission:

| Change | What it does |
| --- | --- |
| P0068, P0071 | Reuse draw state and batch compatible static models |
| P0204, P0205, P0206, P0207, P0208 | SIMD pipeline/sampler lookups and draw sorting; skip redundant descriptor/state commands; merge contiguous world surfaces |
| [P0223](docs/gpu-skinning.md) | GPU compute skinning writes the same vertices bit-for-bit into the draw cache; tension surfaces remain CPU-side |
| P0226 | Pack vertices/indices into shared 32 MB pages and coalesce compatible draws; Vulkan model records use indexed storage |
| P0227 | Vulkan descriptor-indexed textures, samplers and material constants; merge compatible draws even with differing materials |
| [P0234](docs/d3d12-renderer.md#every-texture-within-reach-p0234) | DX12 rewrites game shaders to SM5.1 record-indexed resources, batches models and uses ExecuteIndirect |
| [P0236](docs/d3d12-renderer.md#pipelines-made-in-advance-p0236) | DX12 records pipeline identities and warms them during subsequent map loads, instead of stalling the first draws |
| P0229 | DX12 optimized render-target clear values |
| P0222 | GPU timestamp per pass: shadows, depth, opaque, occlusion, transparency, post and HUD; opt-in via `com_frameTiming 1` |
| P0228, P0232, P0233, P0235 | Vulkan descriptor, synchronization, floating-point edge-case and image-allocation fixes; diagnostic switches and device-loss recovery |

The renderer-specific `r_vkAllResources` and `r_dxAllResources` settings permit comparisons with per-draw bindings
and keep fallback paths for unsupported hardware. See [Vulkan implementation](docs/vulkan-renderer.md) and
[DX12 implementation](docs/d3d12-renderer.md).

### Visual quality

- **P0224:** select model LOD and prop visibility by projected size, not merely distance/FOV. `r_lodDistance` defaults to 2;
  at 720p, 1 restores the original thresholds.
- **P0225:** Medium/High filtering uses 16× anisotropy; Medium blends mips; automatic texture quality uses full-size textures.
- **P0093:** corrected layered-material normal transforms when a map loads, with no per-frame shader penalty.
- **P0116, P0124:** remove unused bloom pass and preserve small highlights above 720p.
- **P0120, P0121, P0122, P0123:** sharp resolution-aware font atlas and HUD/vector art; higher-resolution original equipment icons.
- **P0194:** optional HDR10 with the original colour grade.

## SIMD and CPU performance

**Enhanced Multiplayer, Zombies and Campaign · [Patch records](records/patches.tsv)**

The enhanced builds vectorize model lighting (P0069), visibility (P0070), skeletal animation (P0072–P0073),
collision (P0074), geometry, sorting, audio and bone lookups. Vulkan and DX12 benefit from shared CPU-side changes.

### CPU vectorization

Packaged enhanced Multiplayer, Zombies and Campaign require AVX2 and OS support for YMM registers. The loader checks once at startup.
The game uses compile-time SIMD selection; no repeated CPU-feature dispatch in packaged enhanced hot paths. Narrow SIMD instructions
and scalar tails may still be used where appropriate; this is not an SSE-only compatibility build.

| Hot path | What runs in parallel | What the tests check |
| --- | --- | --- |
| [Model lighting](enhanced/gfx_d3d/r_model_lighting_simd.cpp) | AVX2 writes eight light samples per group directly to pitched rows and quantizes the first eight spherical harmonic coefficients together. | [Output bytes, padding and all eight interior texels](tests/enhanced/test_model_lighting_simd.py) |
| [Visibility](enhanced/gfx_d3d/r_dpvs_static_simd.cpp) | AVX2 tests eight planes at once, with four-plane SSE2 groups and scalar remainders. | [Plane counts from 0 through 16, boundary decisions and unchanged inputs](tests/enhanced/test_dpvs_simd.py) |
| [WASAPI output](enhanced/sound/sound_queue.cpp) | AVX2 resamples six channels in parallel and mixes up to eight float or 16/24/32-bit PCM outputs. | [216 combinations of rate, channel count and sample format, including dropouts and queue wraparound](tests/enhanced/sound_queue_host.cpp) |
| [Cone visibility](enhanced/universal/com_cull_simd.cpp) | Each cone test processes X, Y and Z together. | [Box, conic section and sphere decisions](tests/enhanced/test_cone_cull.py) |
| [Swept collision bounds](enhanced/physics/phys_colgeom_visitor_simd.cpp) | One packed calculation covers all three axes of the sweep. | [Exact bounds, contents mask and geometry cache expansion](tests/enhanced/test_sweep_bounds.py) |
| [Bone matrices](enhanced/gfx_d3d/r_model_skin_simd.cpp) | AVX2 combines two rows per vector and writes three coordinates per row. | [Rounding and all 16 matrix entries, including the four the caller owns](tests/enhanced/test_skin_matrix.py) |
| [Pose conversion](enhanced/gfx_d3d/r_model_skin_simd.cpp) | SSE2 converts quaternions to forward and inverse transforms for mesh skinning. | [Signed zero, translation weights and inverse translations](tests/enhanced/test_skin_matrix.py) |
| [Brush collision](enhanced/qcommon/cm_trace_simd.cpp) | Packed sweep bounds and AVX2 batches of angled faces preserve crossing order and tails. | [Executable trace checks and 250,000 host traces, including face ties](tests/enhanced/test_brush_simd.py) |
| Bone-name cache misses (P0198) | Sixteen 16-bit names per AVX2 group, bounded short lists and end-aligned tails. | [Bone lookup tests](tests/enhanced/test_bone_lookup.py) |
| Draw sorting (P0205) | Unsigned-key comparison networks and eight-wide ordered distance shifts, retaining ties. | [Draw-sort tests](tests/enhanced/test_draw_sort.py) |
| Frustum & direction search (P0210) | Eight box corners / packed directions; preserve early sphere rejects and first maximum. | [Geometry SIMD tests](tests/enhanced/test_geometry_simd.py) |
| Quaternion blending (P0211) | Four components in parallel with exact dot grouping and interpolation cutoff. | [Quaternion tests](tests/enhanced/test_quaternion_simd.py) |
| Audio & voice (P0200, P0201, P0221) | AVX2 six-channel resampling, PCM/float packing and voice rate conversion; 64-frame mixer. | [Voice](tests/enhanced/test_voice_wasapi.py) · [Output](tests/enhanced/test_sound_output.py) · [Mixer](tests/enhanced/test_sound_mixer.py) |

P0209 (AVX2 sound-distance curve) is a **test-only candidate** pending verified Store entry spans; live calls still use the original.

### Measured CPU cost of model lighting

Before the direct-write optimization, packing one 4 × 4 × 4 light volume took **87.72 ns with SSE2** and **46.87 ns with AVX2** on the test host.
The [benchmark's reference implementation](tests/enhanced/renderer_host/lighting.cpp) took 221.03 ns.
All 20,000 randomized correctness cases passed on each run.

![Median conversion times per light volume. Reference 221.03 ns, SSE2 87.72 ns (2.52×), AVX2 46.87 ns (4.72×).](docs/lighting-simd.svg)

The speedups compare the conversion loop with the test reference. They exclude staging copies, GPU uploads and the rest of the
frame. See [Performance](#performance) for the full-game comparison plan.

<details>
<summary><b>Reproduce the lighting benchmark and inspect all 11 runs</b></summary>

On 20 December 2026, the Linux host reported an AMD EPYC 9V74. GCC 14.2 built the tested revision's
host test. Each run checks randomly generated volumes with varying alignments and row pitches, then times
200,000 conversions of a fixed input per implementation in the order shown. One warm-up run was excluded.
The chart uses the median of each column. Speedups divide the reference median by each SIMD median.

From a checkout of [the tested revision](https://github.com/lizardpeter/black-ops-2-decomp/tree/ae439548aafeb8a199ba9b02fab21fb9b2f5be4f), run

```sh
g++ -std=c++17 -O2 -ffp-contract=off -fno-strict-aliasing -DT6_STORE \
  -I. -Iinclude -Itests/enhanced/renderer_host \
  tests/enhanced/renderer_host/lighting.cpp -o /tmp/t6-lighting
# Pin to one available logical CPU. This host used CPU 0.
taskset -c 0 /tmp/t6-lighting
for run in $(seq 1 11); do taskset -c 0 /tmp/t6-lighting; done
```

| Run | Reference (ns) | SSE2 (ns) | AVX2 (ns) |
| ---: | ---: | ---: | ---: |
| 1 | 206.92 | 83.96 | 46.36 |
| 2 | 218.52 | 88.36 | 46.00 |
| 3 | 209.45 | 82.80 | 46.78 |
| 4 | 206.86 | 90.49 | 46.91 |
| 5 | 224.55 | 126.07 | 42.40 |
| 6 | 241.54 | 87.72 | 48.81 |
| 7 | 208.38 | 84.53 | 51.24 |
| 8 | 325.62 | 84.46 | 44.71 |
| 9 | 221.03 | 95.07 | 46.87 |
| 10 | 258.53 | 86.00 | 53.37 |
| 11 | 264.09 | 125.41 | 66.22 |
| **Median** | **221.03** | **87.72** | **46.87** |

Enhanced also has [comparisons against the Store executables](docs/vulkan-renderer.md#shared-renderer-simd-store-mp-and-zombies).
Those require the matching game files. Only the host lighting test was run for the measurements above.

</details>

### Shader translation and validation

The [native Vulkan renderer](docs/vulkan-renderer.md#how-it-is-built) on `main` compiles the game's shader bytecode
to SPIR-V and manages its own pipelines, resources and swap chains. The [shader tests](docs/vulkan-renderer.md#shaders)
compiled and validated **3,923 Multiplayer shaders**. Of 227,495 output components compared, none disagreed with
the reference interpreter. The tests also document skipped comparisons, including 24 shaders with at least one
component they couldn't decide in any run. The Zombies test set covers **3,637 shaders**.

Earlier Vulkan draw-submission work (retained and extended by the GPU-driven paths above):

- **[State reuse](enhanced/gfx_vk/vk_draw.cpp)** carries sampler indices forward and skips repeated pipeline
  lookups, sampler lookups and redundant state commands during command recording.
- **[Static model instancing](docs/vulkan-renderer.md#static-model-instancing-p0071)** groups up to 64 compatible
  models into one draw. It preserves draw order and falls back to separate draws when shader inputs differ or a
  required resource is missing. Set `r_vkModelInstancing 0` to compare with individual draws.
- **[Frame diagnostics](enhanced/qcommon/frame_timing.cpp)** add CPU time for Vulkan presentation and lighting,
  lookup counts, state changes, model batches and batched models to `com_frameTiming 1`. Subtract model batches
  from batched models to count avoided draw submissions per present.

## Gameplay, services and audio

### High frame rates, simulation and exact motion

- **P0095, P0096, P0097:** fixed 5 ms MP/ZM movement steps, partial-step view prediction, precise weapon-delay accounting and frame-rate-independent kick/sway.
- **P0006:** opt-in `com_submillisecondFrames 1` with `com_maxfps 0` or a cap above 1,000; applies in active MP/ZM
  with fixed movement and in active local campaign gameplay when the renderer is ready. Server and game clocks
  retain integer timing. Hybrid waiting (`com_busyWait 0`) is the default comparison; pure busy-wait is optional.
- **P0237:** exact-time visual interpolation makes submillisecond frames useful rather than repeatedly showing the
  same scene. Remaining particle/scrolling-texture/slow-camera effects and campaign kick/sway/path evaluation still
  have millisecond timing. Native Windows gameplay tests beyond 1,000 FPS remain outstanding. A simulated clock verified cadence and call ordering.
- **P0173:** campaign now has native renderer selection, raw input, AVX2, precise caps and explicit-renderer latency work.
  The campaign has its own config and preserves cinematic FOV. The MP/ZM fixed movement and weapon-view overrides and
  developer console are not yet campaign features.

### Loading, stability and long sessions

- Opt-in `com_frameTiming 1` reports CPU p50/p95/p99/p99.9 intervals, loading-to-active times, inflate work, Zombies asset retries,
  Vulkan/DX12 pipeline creation, GPU pass timestamps, and sampled Zombies physical-pool usage/weapon changes.
- Map resource cleanup and detached Zombies entity-buffer cleanup now cover additional unload/restart paths.
- The FastFile/weapon-switch callback audit exercised one million alternating weapon iterations: 2,000,000 model lookups,
  3,000 stand-in rebuild requests and no Hunk allocator callback invocations. This does **not** establish native game leak freedom;
  DObj/animation tree lifetimes and inventory transitions need measured Windows testing.
- Hybrid limiter deadline recovery, signed-clock rollover protection and wrap-safe asset retry timing improve long-running sessions.
  See [loading and weapon allocation diagnostics](docs/enhanced-build.md#reading-a-map-load-trace).

### Audio over WASAPI

- **P0201:** native IAudioClient3 game output, minimum supported shared-mode period, up to eight channels and float/16/24/32-bit PCM;
  AVX2 six-channel resampling, high-rate devices and hotplug/default-device recovery.
- **P0221:** rewritten mixer produces 64-frame blocks instead of 256. Queued mix duration drops from 10.7 to 2.7 ms at 48 kHz,
  and pitched sounds use a 32-tap filter rather than linear interpolation. Updated limiters and stereo effects mixing.
- **P0200, P0102, P0103:** independent WASAPI capture/playback threads, 48 kHz Opus, packet-loss concealment, AVX2 voice rate conversion
  and reduced buffering. The historical voice pipeline test measured 86 ms versus 229 ms before network latency.
- Original stream decoders still supply the mixer; exclusive WASAPI playback remains a roadmap item.

### Local and optional online play

- Offline profiles and Custom Games; repeat matches return to the correct lobby (P0196, P0197).
- Independent [online server](docs/online-server.md) with optional matchmaking, NAT traversal, signed accounts, profile synchronization,
  presence, friends, parties, invitations, player counts and MP leaderboards (P0167, P0168, P0180, P0181, P0182, P0183, P0184, P0190).
  Local play remains the default when no server is configured. Leaderboard coverage is not all modes.
- Online message-of-the-day library with server-selected dated text and optional artwork (P0220).
- Extended Zombies: up to eight players in supported one-team maps, expanded HUD/scoreboard and adjusted spawn/transport behavior
  (P0185, P0186, P0187, P0188); Mob of the Dead and Origins are excluded from this eight-player playlist.
- The unreleased DLC5 maps can be recognized when the user supplies their matching map pack. Expanded map/start-location playlists
  (Solo and Public Match), zone priority, asset-loading robustness and map pool capacity (P0150, P0151, P0152, P0153, P0154,
  P0155, P0156, P0157, P0158). The repository does not include those game assets.
- Local unlock/profile tools, file sharing, offline Theater video export and UI corrections; see the detailed catalog below.

## Fixes

### Why the connection warning appeared at high FPS

The stock game looks back 127 commands to see whether the host acknowledged your input. At one command per frame,
that gives the host about two seconds at 60 FPS and just 127 ms at 1,000 FPS. A healthy connection can trigger the
warning simply because your frame rate went up.

![Stock acknowledgement windows at 60, 240 and 1,000 FPS are about 2,117, 529 and 127 ms. Enhanced uses 2,116 ms at all three rates.](docs/connection-window.svg)

[**P0036**](enhanced/cgame_mp/cg_draw_net_mp.cpp) uses elapsed time. The chart shows the thresholds calculated
from the code at steady frame rates. The [regression test](tests/enhanced/test_connection_interrupted.py) checks
the warning against the original across frame rates.

### Long Zombies sessions

The script engine already allocated space for **262,143 child variables**, but its 16-bit free list stopped
at **65,535**. [P0048](tests/enhanced/test_script_variables.py) connects the full pool with 32-bit indices.
The original allocator can now hand out every slot, free them all and reuse them. This fixes one cause of long
Zombies games ending early. The separate **1,022-entity limit** still applies.

## Patch catalog

The [patch ledger](records/patches.tsv) records **206 patches** through P0237 (IDs are non-contiguous), including
the exact affected functions, implementation scope, tests and candidate status. The following grouped catalog and the
[renderer](#renderers), [CPU/SIMD](#simd-and-cpu-performance) and [security](#security) sections summarize that ledger.
Expand a subsystem to inspect the changes. Not every recorded patch is a validated live-game feature.

<details>
<summary><b>Input, movement and command delivery</b></summary>

| Test | Area | What changed |
| --- | --- | --- |
| [P0002](tests/enhanced/test_mouse.py) | **Raw mouse input** | A dedicated thread accumulates 64-bit device counts. Windows pointer speed, smoothing, acceleration and screen edges no longer change a turn. Menus keep their cursor. |
| [P0003](tests/enhanced/test_mouse.py) | **Sensitivity** | `m_sens` defaults to 1.5. One count turns the camera by `m_sens × 0.0066°` at hip fire and while aiming down sights. Use this setting in place of the old mouse slider. |
| [P0004](tests/enhanced/test_keytime.py) | **Key timing** | Timestamp presses and releases on the game's clock to the millisecond. A partial frame of movement now counts on both edges of a key press. |
| [P0057](tests/enhanced/test_stance_release.py) | **Vehicle controls** | Releasing stance clears the held down input even if you left the vehicle before releasing the key. |
| [P0170](tests/enhanced/test_snapshot_send.py) | **Updates for online players** | Let the faster host updates reach the other players of an online lobby, not only the host and LAN players. Falls back to the original rate while the host struggles. |
| [P0058](tests/enhanced/test_command_rate.py) | **Packet cadence** | Reduce the minimum command send interval for internet hosts from 33 ms to 8 ms. Local and LAN sends already run each frame. |
| [P0059](tests/enhanced/test_command_rate.py) | **Short taps** | Keep sampling every frame. Replace a same-millisecond unsent command only when doing so preserves the earlier press. |
| [P0060](tests/enhanced/test_snapshot_round.py) | **Host updates** | Schedule additional snapshots and lag compensation samples between game frames without speeding up scripts or killcams. |
| [P0163](tests/enhanced/test_game_tick.py) | **One game tick** | Above 20 updates a second, run the whole game 100 times a second, scripts and triggers included, at the same speeds and timings. Start the map with `sv_snapshotRate 100`. |
| [P0171](tests/enhanced/test_snapshot_backup.py) | **Longer client memory** | Keep 1.3 s of the host's updates at 100 a second. The original's 8 updates were lost in one 80 ms hitch, and enough of those ended a Zombies match. |
| [P0036](tests/enhanced/test_connection_interrupted.py) | **Disconnect warning** | Keep the acknowledgement window at 2,116 ms across frame rates. |

</details>

<details>
<summary><b>Frame pacing, latency and CPU scheduling</b></summary>

| Test | Area | What changed |
| --- | --- | --- |
| [P0005](tests/enhanced/test_flip.py) | **Presentation** | Use DXGI flip discard, allow tearing when supported and limit the device queue to one frame. Fall back if the driver refuses flip mode. |
| [P0006](tests/enhanced/test_framepace.py) | **Frame limiter** | Use high-resolution deadlines. A 144 FPS target gets a 6.94 ms interval instead of rounding down to 6 ms. |
| [P0007](tests/enhanced/test_latency.py) | **Input sampling** | Wait for space in the Direct3D presentation queue before reading new input when the swap chain supports it. |
| [P0008](tests/enhanced/test_renderthread.py) | **Idle CPU** | Block the render thread on work events for up to 1 ms at a time instead of repeatedly polling an idle queue. |
| [P0009](tests/enhanced/test_onecpu.py) | **Render overlap** | Default to one CPU frame in flight. Set `r_renderOverlap 1` to let the main thread prepare another frame while rendering finishes. This can raise CPU-limited FPS at the cost of up to one frame of latency. Log work and waits with `com_frameTiming 1`. |
| [P0021](tests/enhanced/test_scrn.py) | **Menu and loading limits** | Separate `com_menuMaxFps` and `com_loadingMaxFps` caps default to 240. Zero leaves only the global cap in effect. |
| [P0054](tests/enhanced/test_frontend_jobs_wait.py) | **Worker jobs** | While waiting for the renderer handoff, the main thread processes queued batches from the front end's 20 job groups. |

</details>

<details>
<summary><b>Local play, profile storage and services</b></summary>

| Test | Area | What changed |
| --- | --- | --- |
| [P0010](tests/enhanced/test_offline.py) | **Offline startup** | Initialize local platform services and saves, suppress external crash reporting and keep ordinary engine UDP available. |
| [P0012](tests/enhanced/test_custom_games.py) | **Custom Games** | Open the native private lobby, initialize starter stats and keep the party together through the map preload. |
| [P0013](tests/enhanced/test_local_demonware.py) | **Local lobby** | Run a local Demonware service inside the game. It handles profile files, presence, publisher data and lobby requests without a separate server process. |
| [P0014](tests/enhanced/test_local_demonware_auth.py) | **Local profile** | Provide the offline profile response in process and supply a default for the Zombies map selector. |
| [P0015](tests/enhanced/test_net_start.py) | **Network startup** | Use loopback for the local service and turn off automatic UPnP discovery. |
| [P0016](tests/enhanced/test_xcurl_provider.py) | **XCurl** | Return the offline result before the provider probes Gaming Services. |
| [P0190](tests/enhanced/test_leaderboards.py) | **Leaderboards** | Write the player's rows after online matches and bring the Leaderboards page back to the Barracks: career, game modes, hardcore, all time, this month and this week. Not for the party games or Zombies yet. |
| [P0191](tests/loader/renderer_choice_test.c) | **Renderer choice** | One DLL with DX11, native Vulkan and native DX12, chosen at startup; no per-draw renderer dispatch. |
| [P0193](docs/d3d12-renderer.md) | **Direct3D 12** | Native DX12 device, commands, shaders and DXGI presentation; tested under Wine and WARP. Later GPU-driven optimizations still need native performance validation. |
| [P0195](docs/low-latency.md) | **Direct3D 12 features** | Static-model batches, Reflex, Anti-Lag 2, XeLL; map pipeline cleanup in both explicit renderers. Vendor integrations tested with stand-ins; real-driver validation pending. |
| [P0194](docs/hdr.md) | **HDR** | Highlights brighter than white on an HDR display, in every renderer. Off until turned on in Settings > Advanced. New: not seen on an HDR display yet. |
| [P0196, P0197](tests/enhanced/test_custom_games.py) | **One match after another** | An offline Custom Games match returns to its own lobby and the next one starts; it used to be disconnected or crash. |
| [P0192](tests/enhanced/test_dual_play_hud.py) | **Field of view scale** | Keep the scale and the grenade icons' sizes the player set; the original put them back to its own at every start. |
| [P0019](tests/enhanced/test_dlc.py) | **Installed content** | Recognize local map packs and personalization content from the game folder. |
| [P0022](tests/enhanced/test_local_demonware_auth.py) | **Offline menus** | Resolve communications and user-created content checks for the local player so the menus no longer report unavailable content by default. |
| [P0025](tests/enhanced/test_offline_name.py) | **Player name** | Save the offline name with the `name` setting, defaulting to `Player`. |
| [P0033](tests/enhanced/test_player_card.py) | **Player card** | Show the local player's name in the menu card even when offline. |
| [P0035](tests/enhanced/test_offline_gamertag.py) | **Lobby identity** | Show the same name in the Custom Games party list. |

</details>

<details>
<summary><b>Console, settings and user interface</b></summary>

| Test | Area | What changed |
| --- | --- | --- |
| [P0017](tests/verify_store_ui_build_default.py) | **Build overlay** | Hide the build number by default. `ui_drawBuildNumber 1` restores it. |
| [P0018](tests/enhanced/test_dvar.py) | **Field of view** | Allow `cg_fov` and `cg_fovScale` to persist across map changes without requiring cheats. |
| [P0020](tests/enhanced/test_dvar.py) | **Defaults** | Start with VSync off and FOV scale at 1.6. Existing saved preferences take precedence. |
| [P0023](tests/enhanced/test_enhanced_config.py) | **Saved settings** | Save extra settings separately in `t6_enhanced.cfg` and `t6_enhanced_zm.cfg`. Write changes through a temporary file. |
| [P0024](tests/enhanced/test_lui_options.py) | **Options menu** | Expose higher FPS caps, menu and loading limits, FOV scale and exclusive fullscreen refresh rates. Stop the Lua reader from feeding the same script repeatedly. |
| [P0026](tests/enhanced/test_console.py) | **Developer console** | Press `~` for commands, history, autocomplete and setting hints. Use `Shift + ~` to toggle the output window. |

</details>

<details>
<summary><b>Display detection, startup and window handling</b></summary>

| Test | Area | What changed |
| --- | --- | --- |
| [P0011](tests/enhanced/test_graphics_startup.py) | **NVIDIA fallback** | If NVAPI is unavailable, try standard Direct3D 11 with single-sample render targets. |
| [P0028](tests/enhanced/test_lui_options.py) | **Vulkan display modes** | Keep native resolution and high refresh rates available even on displays with more than 512 mode combinations. |
| [P0029](tests/vulkan/test_device.py) | **Vulkan startup** | Handle DPI scaling, log GPU and driver details, and fall back to borderless mode if the driver refuses exclusive fullscreen. |
| [P0030](tests/enhanced/test_system_info.py) | **Memory detection** | Report physical memory above 4 GB correctly. This changes the system information the engine sees, without resizing its fixed pools. |
| [P0031](tests/enhanced/test_display_modes.py) | **Direct3D adapter** | Use the device selected during enumeration. Preserve large display modes and choose the monitor's native size by default. |
| [P0034](tests/enhanced/test_refresh_rate.py) | **Direct3D refresh** | Apply per-monitor DPI awareness and request the selected exclusive refresh rate. Zero chooses the highest available rate at that resolution. |
| [P0037](tests/enhanced/test_device_steps.py) | **Device setup** | Check each DXGI setup step and handle windows that have no containing output. |
| [P0038](tests/enhanced/test_wndproc_swap_chain.py) | **Focus changes** | Avoid accessing a missing swap chain when the window loses focus during startup or shutdown. |
| [P0041](tests/enhanced/test_wndproc_fixes.py) | **Windows session lock** | Resume only a game the lock event paused. Check window-position settings and cursor state before using them. |
| [P0042](tests/enhanced/test_vid_restart_display.py) | **Video restart** | Restore the settings to the actual resolution and fullscreen state if the display refuses a switch. |

</details>

<details>
<summary><b>Textures, geometry, effects and screenshots</b></summary>

| Test | Area | What changed |
| --- | --- | --- |
| [P0043](tests/enhanced/test_vertex_data.py) | **Vertex uploads** | Restart a full dynamic vertex buffer before the next batch runs past its end. |
| [P0044](tests/enhanced/test_material_lookup.py) | **Material lookup** | Stop when a shader constant or texture is absent from the material table. Refresh every affected row of a multi-row pixel constant. |
| [P0045](tests/enhanced/test_image_upload.py) | **Texture uploads** | Use the full eight-byte texel size for 16-bit RGBA formats and copy each 3D mip slice at the correct depth offset. |
| [P0046](tests/enhanced/test_resample.py) | **Screenshot scaling** | Resample all supplied channels and handle the last pixel without writing past the source. |
| [P0047](tests/enhanced/test_render_targets.py) | **Render targets** | Report the failing creation step and error code before a missing color or depth target can be used. |
| [P0049](tests/enhanced/test_xmodel_batches.py) | **Model textures** | Split batches when texture overrides or depth ranges differ so weapons and world models retain their own state. |
| [P0050](tests/enhanced/test_ui_quads_replace.py) | **UI images** | Separate adjacent UI quads when their replacement images differ. |
| [P0051](tests/enhanced/test_emissive_fx_source.py) | **Emissive effects** | Give the effects pass the resolved scene and depth textures on the state it actually draws with. |
| [P0052](tests/enhanced/test_triangle_normals.py) | **Geometry normals** | Pack each vertex's own X, Y and Z components into its normal. |

</details>

<details>
<summary><b>Voice, capture and scripting</b></summary>

| Test | Area | What changed |
| --- | --- | --- |
| [P0001](tests/enhanced/test_voice.py) | **Windows microphone** | Leave system recording levels and mute settings untouched when voice chat starts or shuts down. |
| [P0055](tests/enhanced/test_mic_mute.py) | **In-game mute** | `winvoice_mic_mute` stops new audio at capture before it enters the voice queue or a WebM stream. |
| [P0056](tests/enhanced/test_mic_mute.py) | **Microphone gain** | Clamp amplified samples to the signed 16-bit range to prevent loud audio from wrapping into distortion. |
| [P0102](tests/enhanced/test_voice_path.py) | **Voice codec** | Opus at 48 kHz and 64 kbit/s instead of Speex, with a decoder for each player and lost packets made up for. |
| [P0103](tests/enhanced/test_voice_path.py) | **Voice delay** | Send each frame at once and buffer less: 86 ms from microphone to speaker in the test instead of 229, before the network. |
| [P0201](tests/enhanced/test_sound_output.py) | **Sound through WASAPI** | IAudioClient3 low-latency output replaces XAudio2; AVX2 resampling and multichannel format conversion, native device-rate support up to 1536 kHz and device-change recovery. |
| [P0200](tests/enhanced/test_voice_wasapi.py) | **Voice through WASAPI** | Play and record with `IAudioClient3`'s shortest buffer instead of DirectSound, on threads of its own. |
| [P0104](tests/enhanced/test_flac.py) | **Streamed sound** | Decode music and other streamed sounds with FLAC 1.5.0 instead of 1.2.1, sample for sample the same. |
| [P0141](tests/enhanced/test_vpx.py) | **Movies and video stream** | Play and encode VP8 with libvpx 1.17.0 instead of 1.1.0: the same pictures, and faster encoding. |
| [P0142](tests/enhanced/test_jpeg.py) | **JPEG pictures** | Read and write JPEG with libjpeg-turbo 3.2.2: progressive pictures load, and odd widths are no longer slanted. |
| [P0143](tests/enhanced/test_deflate.py) | **Compression** | Compress with zlib 1.4 instead of 1.2.3: the same format, the same size or smaller. |
| [P0140](tests/enhanced/test_ecc.py) | **Connecting to players** | Agree on session keys with libtomcrypt 1.18.2 instead of 1.17, and check another player's key more strictly. |
| [P0053](tests/enhanced/test_camera_enable.py) | **Camera capture** | Report success to the Lua interface when the WebM camera and its image are ready. |
| [P0048](tests/enhanced/test_script_variables.py) | **Script variables** | Make all 262,143 preallocated child variable slots usable in Multiplayer and Zombies. |

</details>

<details>
<summary><b>Additional timing, stability, rendering and diagnostic fixes</b></summary>

| Patch | Change |
| --- | --- |
| P0088 | Initialize melee-assist command outputs consistently. |
| P0089 | Print per-entity-type diagnostics before entity-pool exhaustion; does not increase the 1,022-entity limit. |
| P0094 | Release map world buffers, vertex colours and index buffers on unload. |
| P0105, P0106 | Harden movie/camera textures and the Atari emulator's display path. |
| P0108, P0109 | Skip unknown draw-surface types and recover cleanly from high-resolution screenshot failures. |
| P0113, P0115 | Graphics object creation, release, brightness preservation and sampler-table fixes. |
| P0119 | Restore minimize button; re-create exclusive-fullscreen buffers on monitor change. |
| P0125 | Correct animated material clocks and avoid consuming mesh slots for rejected effects. |
| P0133, P0137 | Correct high-resolution screenshot frame tagging and texture ownership. |
| P0164, P0172 | Release Vulkan-specific resources correctly when changing shadow quality, ending films or unloading glass geometry. |
| P0169 | Give clients longer to connect to hosts that are still loading. |
| P0202, P0203 | Packed cone visibility and swept geometry bounds across three axes with exact boundary behavior. |
| P0230 | Keep enhanced replacement calls from being silently bypassed by compiler inlining. |
| P0231 | Clean process shutdown after game teardown, with a 10-second watchdog if exit stalls. |

</details>

<details>
<summary><b>Additional profiles, game content, UI and capture fixes</b></summary>

| Patch | Change |
| --- | --- |
| P0075 | Complete DLC discovery without waiting out the content timeout. |
| P0110, P0114, P0117, P0118 | Correct text-field scrolling, Lua file-name handling, console editing and HUD message limits. |
| P0130 | Local file-share uploads/downloads/deletes. |
| P0131, P0132 | Avoid offline achievement and invalid-enum settings crashes. |
| P0134, P0135, P0136 | Local unlock command, persistent local account identifier and correct saved-file authors. |
| P0138, P0139 | Dedicated Theater capture thread and offline WebM export to the save folder. |
| P0160, P0162 | Fix scratch-image display and avoid starting downloads for nonexistent MOTD artwork. |
| P0161 | Local online service supplies bandwidth and publisher-data responses; host rate behavior restored. |

</details>

## Security

Enhanced checks incoming data before using it. The faithful build preserves the original behavior for comparison.
The [security review](docs/security.md) and [bug records](records/bugs.tsv) cover remaining risks, including
network snapshots and Theater playback.

| Test | Area | What changed |
| --- | --- | --- |
| [P0027](tests/enhanced/test_q_shared.py) | **Info strings** | Check space for the terminating byte and keep key removal inside the destination buffer. |
| [P0032](tests/enhanced/test_partyhost.py) | **Party joins** | Reject invalid party sizes and stop parsing truncated requests that could hang the host. |
| [P0039](tests/enhanced/test_url_load_bounds.py) | **Remote images** | Bound picture downloads to the 1 MB buffer and update textures only after a successful map. |
| [P0040](tests/enhanced/test_jpeg_bounds.py) | **High-resolution screenshots** | Encode JPEG output in bounded stages and retry when the destination is too small. |
| [P0061](tests/enhanced/test_msg_compress.py) | **Compressed messages** | Check the compressed input length and limit the decoded output. |
| [P0062](tests/enhanced/test_partymigrate.py) | **Host migration** | Discard truncated or oversized nominee lists before updating migration state. |
| [P0063](tests/enhanced/test_cl_parse_gamestate.py) | **Destructible objects** | Validate a complete list and its piece counts before committing the client's game state. |
| [P0064](tests/enhanced/test_destructible.py) | **Reference server** | Apply the corresponding destructible list checks to the PC reference server. |
| [P0065](tests/enhanced/test_voice_incoming.py) | **Voice data** | Validate the speaker index before accessing per-player audio buffers. |
| [P0066](tests/enhanced/test_dynentity_gamestate.py) | **Dynamic entities** | Check model and brush identifiers against the loaded map before applying state changes. |
| [P0067](tests/enhanced/test_live_stats.py) | **Stat updates** | Reject fields larger than the receiving buffer in Multiplayer and Zombies. |
| [P0189](tests/enhanced/test_party_senders.py) | **Lobby messages** | Take rejoin, profile, voice and local-join messages only from the lobby's host. |
| P0076, P0077, P0078, P0079, P0080 | **Snapshot decoding** | Validate entity, player, HUD and delta fields before applying incoming state; reject malformed or incomplete messages. |
| P0081, P0082, P0083, P0084, P0085, P0086 | **Theater decoding** | Reject malformed replay entities, clients, actors, headers, footers and compressed blocks. |
| P0087 | **Server commands** | Validate command arguments before dispatch. |
| [P0100](tests/enhanced/test_inflate.py), [P0101](tests/enhanced/test_png_reader.py) | **Modern parsers** | Replace old inflate and PNG decode implementations; bound inputs and outputs. |
| P0107, P0111, P0112 | **Online data** | Bound population image processing, group counts and service replies. |

## Performance

**Matched Windows hardware comparisons are pending.** We'll compare stock DX11 and all three enhanced backends
in the same scene with matched settings. A shorter packet interval alone can’t tell us how long a click takes to appear on screen.

| Metric | Stock D3D11 | Enhanced D3D11 | Enhanced Vulkan | Enhanced DX12 |
| --- | ---: | ---: | ---: | ---: |
| Average FPS ↑ | — | — | — | — |
| 1% low FPS ↑ | — | — | — | — |
| 99th percentile frame time ↓ (ms) | — | — | — | — |
| Click-to-photon latency ↓ (ms) | — | — | — | — |
| Game CPU usage ↓ (%) at a matched FPS cap | — | — | — | — |

### Measured submission and loading improvements

These are documented development measurements, not a matched Windows hardware benchmark or an FPS claim.
Each comparison is local to its own test scene/configuration.

| Optimization | Before | After |
| --- | ---: | ---: |
| Vulkan shared geometry: shadow/depth draw commands (P0226) | 1,025 | 72 |
| Vulkan shared geometry: total frame commands (P0226) | 2,135 | 865 |
| Vulkan shared geometry: index-buffer bindings (P0226) | ~900 | 15 |
| Vulkan resource-indexed submission (P0227) | 1,782 draws | 365 recorded commands |
| DX12 resource-indexed submission (P0234) | ~2,600 commands | ~395 recorded commands for 2,110 draws |
| DX12 in-draw pipeline builds, cold vs second load (P0236; Wine/software Vulkan) | ~560 | 5 |
| Mixed-sound queued duration (P0221) | 10.7 ms | 2.7 ms |

Sources: [enhanced-build measurements](docs/enhanced-build.md#multiplayer-enhancements),
[DX12 pipeline warm-up](docs/d3d12-renderer.md#pipelines-made-in-advance-p0236).
Audio queue duration is **not** measured microphone-to-speaker or click-to-photon latency.

<details>
<summary><b>Earlier Intel Arc observation · unoptimized Vulkan build</b></summary>

An [early laptop run](docs/vulkan-renderer.md#optimisation) reported roughly 70 FPS with Vulkan and 180 FPS
with the original Direct3D game. Vulkan was built with `-O0` at the time. It now uses `-O2`, while the default
Direct3D reconstruction still uses `-O0`. A new comparison needs to record compiler flags and separate
optimized builds from development builds. The table above reserves space for matched runs across all three enhanced backends.

</details>

<details>
<summary><b>Existing measurements · Wine 9.0 · software rendering only</b></summary>

These older DX11 and Vulkan **enhanced** runs were at 1280 × 720 on two CPU cores with no GPU. These runs check the rendering paths
under Wine. These figures don't predict performance on a Windows GPU.

| Scene | D3D11 via wined3d / llvmpipe | Vulkan via lavapipe |
| --- | ---: | ---: |
| Main menu · mean FPS | 6.6 | 7.3 |
| Main menu · render thread per frame | 168 ms | 137 ms |
| In match · Choose Class screen · FPS | 0.8 | 1.0 |

[See the test setup, sample counts and observations](docs/vulkan-renderer.md#running-under-wine)

</details>

<details>
<summary><b>How we'll compare builds on Windows</b></summary>

- Repeat the same offline map route, player count and camera path. Record the game version, commit, CPU, GPU,
  driver, Windows build, resolution, refresh rate, FOV, quality, VSync and render overlap.
- Warm up each build, then rotate the run order. Capture at least three 60-second runs per build with the same
  frame capture tool. Publish the median, range and raw captures with each result.
- Run uncapped for throughput. Compute average FPS from frames divided by elapsed seconds, and 1% low FPS from
  1,000 divided by the mean of the slowest 1% of frame times in milliseconds.
- Repeat at a cap all builds can sustain. Compare game process CPU time as a percentage of total logical CPU
  capacity. Record the achieved FPS alongside it.
- Measure click-to-photon latency separately with a hardware sensor or high-speed camera. Use the same input,
  display region and cap. Report the median across at least 30 trials and state the measurement resolution.

For additional diagnostics, enable `com_frameTiming 1` in Enhanced. Once a second, the game logs FPS, work and
wait times to `t6_frame_timing.log` or `t6_frame_timing_zm.log`. Current summaries also include CPU interval percentiles, GPU pass timestamps on explicit backends, loading-to-active intervals, and opt-in allocation/asset diagnostics. Displayed-frame percentiles and optical latency still require external capture.

</details>

## Beyond gameplay

| Project | What works today |
| --- | --- |
| [Bink video](docs/dll-reconstruction.md) | Reconstructed keyframes, dependent frames, registered output buffers and playback state. The project records a 704-frame smoke test across the Store clips. |
| [XCurl](docs/dll-reconstruction.md) | The option dispatcher passed 1,088 comparisons across 68 selectors. Separate tests cover UTF-8 conversion, string ownership and handle lifetimes. Both original DLLs are still imported at startup. |
| [Map and model readers](docs/assets.md#done-since-by-kind) | Decode world geometry, static model placements, collision brushes, material channels, streamed textures, bone hierarchies and skin weights. The project checks Python readers against their Rust counterparts for the Forge importer. |
| [External libraries](docs/external-libraries.md) | Upstream source for the open-source libraries in the exes (libvpx, libpng, zlib, libjpeg, Speex, FLAC, LibTomCrypt, Xbox Live) at the versions the game links. The enhanced build runs current zlib, libpng, FLAC, LibTomCrypt, libvpx and libjpeg-turbo instead, and Opus in place of Speex. |
| [Function verification](docs/verification.md) | Compare reconstructed behavior against original code in an emulator and through native Store replay. [Generated status](STATUS.md) tracks each build separately. |

## Roadmap

These are development goals. The [full roadmap](docs/roadmap.md) provides subsystem details; this table distinguishes shipped changes awaiting validation from future work.

| Stage | Work | Next milestone |
| --- | --- | --- |
| **Benchmarking** | [CPU/SIMD](#simd-and-cpu-performance) and [renderers](#renderers) | Matched native Windows MP, ZM and campaign runs; visual parity, p99, GPU costs and latency across DX11/Vulkan/DX12. |
| **Validation** | [Vulkan](docs/vulkan-renderer.md#milestones) and [DX12](docs/d3d12-renderer.md#still-to-do) | Verify new GPU-driven paths, Intel Arc driver fixes, real driver latency integrations and campaign DX11/DX12 on physical GPUs. |
| **Validation** | [HDR](docs/hdr.md) and exact-time motion | Physical HDR display tests; native >1,000 FPS gameplay and motion verification. |
| **In progress** | FastFile loading and allocation audit | Measure cold/warm loads and native weapon-switch/DObj/Hunk retention; profile before claiming leak removal. |
| **In progress** | [Profiles](docs/roadmap.md#player-profile-in-progress) | Connect local storage to rank, XP, prestige, calling cards, emblems and clan tags. |
| **Planned** | [Security](docs/security.md) | Add validation and regression tests for the remaining snapshot and Theater readers. |
| **In progress** | [Input and timing](docs/roadmap.md#latency-and-presentation) | Extend exact-time coverage to remaining visual effects and campaign weapon motion; validate fixed-step simulation and late latch. |
| **Planned** | [Audio](docs/roadmap.md#audio) | Exclusive playback as an option (shared low-latency WASAPI is in: P0200, P0201). |
| **Planned** | [CPU scheduling](docs/roadmap.md#threading) | Profile main-thread stalls and worker utilization before scaling worker counts with CPU cores. |
| **Long term** | [Networking](docs/tick-rate.md) | Evaluate a lower interpolation margin and a higher simulation rate while preserving script and replay timing. |
| **Long term** | [Game modules](docs/roadmap.md#one-executable-for-mp-zm-and-campaign-open) | Reconstruct Multiplayer, Zombies and Campaign behind one executable. Explore a [subsystem-by-subsystem Rust port](docs/roadmap.md#rust-rewrite) against the verified C++ implementation. |

**Under consideration** · Direct GPU-visible uploads on Resizable BAR hardware, ultrawide HUD scaling,
custom maps and scripts, offline unlocks, a higher Zombies entity limit and frame-rate-independent Theater playback.

## Build and test

On Linux, use **Python 3.12** and **LLVM 23** with Clang, LLD and LLVM tools on `PATH`, as in
[CI](.github/workflows/check.yml). From the repository root, place the matching executables in
`originals/t6mp_msstore.exe`, `originals/t6zm_msstore.exe` and/or `originals/t6sp_msstore.exe` for the modes you want to build.
The tools check their SHA-256 hashes against [target.toml](target.toml).

```sh
python3 -m pip install -r tests/differential/requirements.txt
# Recommended: every renderer in one DLL per mode (Graphics > Renderer)
python3 tools/build_runtime.py --build t6mp_msstore --all-renderers
python3 tools/build_runtime.py --build t6zm_msstore --all-renderers
python3 tools/build_runtime.py --build t6sp_msstore --all-renderers
```

The combined package is written to `build/<build>/runtime-all/`. For single-renderer packages use no renderer flag
(DX11, `runtime/`), `--vulkan` (`runtime-vulkan/`) or `--d3d12` (`runtime-d3d12/`).
Use only one of these renderer options. Copy the appropriate loader, mode DLL and accompanying files
according to the [installation guide](docs/enhanced-build.md#installing).

| Mode | Build ID | Enhanced DLL |
| --- | --- | --- |
| Multiplayer | `t6mp_msstore` | `t6_enhanced.dll` |
| Zombies | `t6zm_msstore` | `t6_enhanced_zm.dll` |
| Campaign | `t6sp_msstore` | `t6_enhanced_sp.dll` |

All packages require AVX2 and OS YMM-state support. Use your own matching Store installation; the original game
executables/assets are not replaced by a standalone fully reconstructed game.

<details>
<summary><b>Build the faithful libraries and compare functions with the originals</b></summary>

The [2013 dedicated servers](docs/builds.md) supply symbols and the 2015 Steam executable helps identify
related code. The x64 Store executables are the targets. With access to the project's reference files, run

```sh
for b in CoDMPServer_PC t6mp t6mp_msstore t6zm_msstore; do
  python3 tools/fetch_originals.py "$b" originals --only exe
  python3 tools/build_recon.py --build "$b"
  python3 tests/differential/run.py --build "$b" --check-records
done
```

The differential tests run both functions under Unicorn. Native replay also compares Store functions side by side
on the host. A behavioral match covers the tested inputs. See [verification](docs/verification.md) for the
test boundaries and [matching](docs/matching.md) for how functions are identified across builds.

</details>

[Contributor guide](AGENTS.md) · [Ghidra workflow](.github/workflows/ghidra.yml) · [Generated status](STATUS.md)
