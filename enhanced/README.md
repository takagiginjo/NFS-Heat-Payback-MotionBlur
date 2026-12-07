# NFS Heat Enhanced — Mucha Gente alpha 0.1

This is an experimental integration build, not a completed graphics overhaul. The original main branch and v0.11 motion blur source are unchanged. The source of the DLAA backend is adapted from TheWeaklessOne/nfs-heat-dlss, commit 1e1c3c84b5cd0e26e1b6c0642ffeed3812ab5332, MIT (see LICENSE-upstream.txt). Official NVIDIA NGX only. No OptiScaler-NR, ASI bridge, MinHook or neural rendering in the new add-ons.

## Install
Use ReShade 6.8 full add-on support as dxgi.dll. Copy the two main add-ons and nvngx_dlss.dll alongside NeedForSpeedHeat.exe. Use the original Heat Fix v1.3 reshade/dinput8.dll supplied by the user; do not overwrite another dinput8.dll without backing it up. The probe is optional and should be installed only for diagnostics. Remove old versions of the same add-ons and old DLAA/OptiScaler proxies after backing them up. Do not distribute third-party binaries without permission.

Native TAA and 100% render scale required. DLAA is OFF by default in a fresh configuration; enable in the ReShade Add-ons tab. If it fails, inspect ReShade.log. F9 disables the companion until restart. Native output selection fails closed if more than one plausible output UAV exists; this requires a trace before further work. No reduced-resolution DLSS yet. Build success is not runtime validation.

## Post-processing capture
EBX source files confirm FilmGrainComponentData, ClarityFilterComponentData/SharpeningScale and AntiAliasComponentData/PostSharpeningAmount. No GPU parameter mapping is verified. No sharpening/grain/HBAO patch is enabled. The probe is read-only, captures up to 96 unique full-screen-like PS/CS passes, and temporarily causes readback stalls. On the same scene, with DLAA off and blur intensity 0, capture once with the original Frosty sharpening mod disabled and once enabled, using "Capture next scene" in the probe overlay, closing the overlay within one second. Wait for the capture to end and ZIP HeatPostFXTrace. Capture daytime, wet night and garage separately if needed. This is not guaranteed to include every candidate pass.

## Ghosting isolation
Test TAA/blur off, DLAA/blur off, TAA/blur on, DLAA/blur on with the same camera and road. Keep wheel blur and passing car blur intact. Inspect body edges and wet reflections. No new car mask or reflection rejection is enabled. No HBAO improvements or sharpening removal are claimed.

## Build
Use the workflow "Build Heat Enhanced Alpha" on the heat-enhanced-alpha branch. It builds the untouched v0.11 blur, experimental companion and probe using ReShade v6.8.0 and NVIDIA DLSS SDK v310.9.16. Keep the user-supplied Heat Fix local. Confirm third-party runtime distribution rights before publishing.


## Alpha 0.2 — native controls and experimental protection

Replace both main add-ons together. The DLAA companion keeps its existing filename and configuration section. DLAA at 100% render scale was previously validated; DLSS Quality at 70% in Heat's menu (67% also accepted if configured externally) is experimental and requires restart after mode selection. No Neural Rendering.

Native PostFX controls use exact captured shader SHA-256 identities and copy only the bound CB0 window into private GPU buffers, leaving the original shared ring buffer untouched. 100% preserves stock. Film grain defaults to 0% (tonemap PS 2C028EF1, CB0[7].xyz and enable bit 0x2). Stock TAA sharpening defaults to 0% (CS 12B6F754, CB0[23].y); DLAA already replaces this output. Native AO intensity defaults to 100% (CS 17C5D9E4, CB0[7].y), radius defaults to 100% (CB0[7].w), bounded 50–150%. The sample count and AO resolution are not changed. These overrides are not yet runtime validated. The second Clarity sharpening pass has not been mapped. For vanilla comparisons set grain/sharpening/AO intensity/radius to 100%. Check the patched-draw counters; if the bound window differs, the patch is skipped. F9 disables reconstruction, not PostFX.

Motion blur v0.12 alpha adds separate silhouette spill and bright-trail rejection sliders. Both default to 0%, preserving the baseline behavior. These are heuristic depth/velocity/brightness rejection, not semantic car masking or direct SSR fixes. Start with 25–50% and compare moving wheels, car body edges and wet-road reflections. Main branch v0.11 is unchanged.

Keep the optional diagnostic probe out of the game directory for ordinary benchmarking. Retain the user's unmodified loading fix in its ReShade-compatible dinput8.dll configuration.
