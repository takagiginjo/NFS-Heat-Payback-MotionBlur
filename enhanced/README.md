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
