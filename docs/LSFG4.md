# Optional LSFG 4 generator (verified graph pack)

Prism5 contains an optional, explicit **LSFG 4** frame-generation mode (`fg_mode = lsfg4`).
It does not bundle, download, or upload any Lossless Scaling binary, shader, or pack.
The user supplies one graph pack at:

```
/data/prism5/lsfg4.ngp
```

The mode is independent of the active upscaler, motion vectors, and depth. It consumes
only the two ready post-tonemap swapchain frames, so it works with OFF, FSR 3.1, FSR 4
INT8, PSSR, and any other scaler, and does not require a title profile or 3D MV capture.

## Pack requirements and verification

Only SHA-256 allow-listed packs are accepted. The allow-list contains the
**3840x2160, Flow Scale 50% and 33%** reference packs and the user-supplied
**2560x1440** builder pack (300 real passes per state, matching the 33% graph shape):

```
SHA-256 7c1cb46ecbb12c69514cc63f604bc85f57874dc9d04cfa45336556fa05df9a80
SHA-256 2208c528f2a3ac5ab8f57bf0b6d609a645f12ddcd3d458560a2a098ea694603d
SHA-256 53ef356c5626d47406b63cb1fa8368490016ed2dff0d7af162160fb7010022f5
```

Validation order is fail-closed and happens before any GPU-visible allocation:

1. File size limit (640 KiB), magic, frame size (must match an allow-listed pack), and SHA-256 allow-list.
2. `ng_graph_check` (structure, checksum, shader files, bindings, roles, lists, limits).
3. `ng_graph_open` for the allow-listed pack's own frame size with two added-frame slots.
4. Direct-Memory work-image headroom check (work images + 64 MiB reserve for the game).
5. Allocation of the fixed graph part inside the pack shaders' 32-bit address range and
   allocation/clearing of work images; placement and cache flush. For the verified pack
   (`address32_hi = 2`) the fixed part requests `[0x200020000, 0x300000000)`; the PS5 module
   scans free VA holes there and maps with hinted `MAP_FIXED|NO_OVERWRITE` (`0x90`) or an
   advisory hint, validates the returned range, unmaps wrong-range results, and varies
   physical alignment/type instead of repeating the same failing mapping.

Missing, unreadable, oversized, unverified, malformed, wrong-size, out-of-reach, or
out-of-memory packs leave the original game frames untouched and report a clear reason
in the module log and degradation status. There is no automatic fallback to, or swap
with, another generator; existing OFF/FSR 3.1 FG/MOTION modes remain unchanged.

The pack is created locally by the user with Swordpdf's GPL-3.0-or-later `ps5-fgng`
pack builder (investigated at branch `main`, commit
`d0417f5a06980b3cebbaa4f03237d4f064930f72`; runner commit
`818e3108fc49ed38324f4fdb3623a7db08ff30a0`). The builder kit, `Lossless.dll`, `.ngp`
packs, and proprietary shader files must not be committed to this repository or uploaded
by CI. See `third_party/ps5-fgng/README.md` for provenance, GPL-3.0-or-later attribution,
modifications, and complete-source notes.

## Supported settings

- x2 and x3 (`fg_multiplier = 2` or `3`). x3 requires at least 4 owned scanout buffers and
  a 100+ Hz display path, matching the existing x3 pacing gate; otherwise x2 is used.
- `fg_antilag` / Low Latency pacing remains the existing flip-pacer Anti-Lag path.
- `fg_hud_protect` is **explicitly unsupported for LSFG 4** and shown disabled in the
  Web UI with a warning: the verified LSFG 4 pack has **no UI masks**, so HUD/minimap are
  part of the finished frame the pack moves. The saved HUD Protection value is preserved
  for other generators (OFF/FSR 3.1 FG/MOTION). Prism5 logs the limitation, reports it in
  the degradation status, does not rewrite pack shaders, and does not silently substitute
  another generator.
- No Flow Scale UI option is exposed: only exact reference hashes are trusted.
- Prism does not change the PS5's display setting. When game buffers are larger than the
  verified pack, Prism scales captured frames down to pack size and generated frames back
  up to the game's registered output size. Smaller game buffers than the pack remain
  unsupported and keep the original frames.

## History reset and format changes

Graph history is restarted on:

- camera cut / scene reset (`opti_flip_pacer_notify_camera_cut` / `inputs->reset`),
- HDR<->SDR format change,
- swapchain re-registration / resolution change,
- a missed frame or an unconsumed graph step,
- mode pause/resume, teardown, or backend re-init.

The first graph frame after a restart runs only the REAL history list and never presents
an unwritten added frame. HDR10 and SDR swapchain descriptors are passed with their real
format; scaled HDR output remains a hardware-validation item.

## Command buffer / memory design

- Existing generated-block limit `OPTI_FLIP_FG_MAX_WORDS` remains **8192**; the shared
  pipeline scratch, fixed pacer arrays, and legacy modes are not enlarged.
- LSFG 4 has its own lazily allocated CPU shadow storage (`OPTI_FLIP_LSFG_MAX_WORDS =
  32768`, enough for FGNG's 22,072-word 4K x3 frame) and a dedicated larger staging slot
  only for LSFG 4. Graph internal barriers use their own monotonic fixed-part fence;
  only the prepended opening barrier is restamped per flip.
- Progress is driven exclusively by a monotonic real-game-flip counter from the Flip
  Pacer (both AGC and VideoOut paths); worker ticks, scaler frame callbacks, and generated
  flips never advance the graph. Repeated worker ticks without a real flip keep the same
  token and do not advance history or invalidate the prepared blocks.
- Block handoff uses explicit generations. A real-flip hook claims the published LSFG
  generation at entry before advancing the token; the worker never clears `swap_fg_ready`
  or rewrites slots while a generation is published, claimed, being read, or draining a
  VideoOut submit. It defers without spinning or blocking the hook, then publishes the next
  generation with its own ID and matching per-slot tags. Retirement is generation-specific:
  AGC retires in the hook (including early passthrough paths), while VideoOut transfers the
  claim to the submitted ring slot and the Present Worker retires it after submit or
  failure. A late retire therefore cannot clear a newer generation, and a tick that runs
  during a hook can neither wipe the block that hook needs nor have its fresh block consumed
  by that same hook.
- Every real flip builds bounded PM4 variants for the swapchain-buffer/rotation matrix
  from one logical graph-state advance; warmup (`adds=0`) is still injected/consumed as a
  real step so the following x2/x3 step continues history without a restart. Per-frame
  blocks are single-use and fall back to original frames if the game's present DCB has
  insufficient room.
- Work images are Direct Memory cleared and flushed before first use. Teardown drains the
  GPU, clears pacer blocks, destroys the graph (and unmaps/releases work images, fixed
  part, and file buffer) before rest-mode/module exit. Phase 1 initialization reads the
  pack only on the worker path; hot render-thread callbacks remain lock-free.

## Hardware validation still required

CI uses synthetic packs only. Host tests cover synthetic warmup (`adds=0`) continuing
without repeated history restarts, x2/x3 generated-frame presentation, the high-range
fixed mapping retry/validation logic, and a deterministic tick-during-hook race regression
for both AGC and VideoOut (no prior block, generated warmup/x2 blocks, delayed worker, and
an early no-FG passthrough retiring its claim). Before a console claim, test on both PS5 Base and
PS5 Pro: valid reference pack, fixed mapping inside `address32_hi=2` while game VMAs fill
the window, x2/x3, OFF/FSR/PSSR scaler combinations, HUD Protection UI/limitation
(known pack limitation), Anti-Lag, scene cuts/teleport, HDR toggle, resolution changes,
DMEM pressure, game present-DCB room, non-AGC VideoOut flip path, pause/rest mode, and
teardown/relaunch without leaks or GPU faults. No FPS promise is made from host tests.
