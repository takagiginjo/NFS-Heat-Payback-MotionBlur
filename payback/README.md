# Payback Enhanced SDR — alpha 0.3

Independent native SDR add-on; no RenoDX shader assets, HDR hooks, swapchain format changes, or tonemapper replacement. Install ReShade 6.8 full add-on support. Remove RenoDX and the earlier probe from the game directory for baseline testing. Replace NFSPaybackEnhancedSDR.addon64 with this build. Keep TAA enabled and resolution scale at 100%.

The native controls are now mapped against the original Payback capture:
- Post-TAA sharpening: CS E99E4AE2, CB0[22].w, default 0%. This scales the display sharpening coefficient (3.5 times the parameter) after the unsharpened temporal history store.
- Grain: PS 17302841, CB0[1].xyz, default 0%; bloom: same shader CB0[7].xyz, default 100%. Original LUT, tonemapping and distortion untouched.
- AO intensity: CS 1F594247, CB0[3].x, default 100%, scales AO exponent. AO radius and higher resolution are not implemented.
- Optional Vector Motion Blur: PS C3C044E3, exact captured hash and view/constant-window checks. Heat-derived centered motion-vector sampling, 32 taps, shutter 50%, rejection 50%, optional silhouette and bright-trail protection at 0%. Shutter zero disables blur while replacement is enabled; disabling VMB restores stock. Experimental, not gameplay validated.

Turn on Enable verified native controls and compare at 0 vs 100% sharpening and grain. Independently enable VMB and compare at shutter 0/50/100. Check applied and skipped counters. Capture baseline with both overrides off; if a shader changes it remains stock. Send ReShade.log and new screenshots/trace. Clarity sharpening, CA, DLAA/DLSS, FOV and advanced AO are pending.

All original game shaders remain installed, and no original bytecode is distributed.

## Alpha 0.3 — Rockport atmosphere
Opt-in GPU-only grade after stock tonemap PS 17302841. It copies the existing R10G10B10A2 scene to a same-format scratch texture, grades RGB and recomputes luminance alpha, then restores game state. No swapchain hooks or HDR conversion. The capture identifies CS 136E294B consuming that scene alongside a separate UI texture; actual UI appearance requires gameplay verification. The preset button sets contrast 112%, saturation 88%, vibrancy 92%, temperature -10%, shadow tint 18%, highlight warmth 8%, black crush 10%, vignette 12%, native bloom 135%, AO 140%, grain and TAA sharpening zero. Existing VMB unchanged. No new bloom kernel.

## Native DLAA / DLSS investigation
Original Payback capture CS E99E4AE2 (11604 bytes) shows 8x8 groups, 512-byte active CB0 window, depth t0 (view format 21), motion t1 (34), color t3 (10), temporal history t4 (10), display u2 (10), history u3 (10), auxiliary u0 (61), all at 1920x1080. The unjittered/jittered inverse projection rows 11–14 and 15–18 are compatible with the Heat basis decoder in this single sample: recovered jitter (-0.14845,+0.24485) pixels. This is not yet proof of a reliable temporal sequence. CB0[22].x and .z are candidates for exposure ratio and frame time respectively; do not reuse Heat's CB0[23/24] metadata without validation. The final composite is a compute shader, CS 136E294B, not Heat's final pixel shader. Native DLAA is the first target; DLSS SR requires a separately validated compositor path at reduced render scale. No NGX reconstruction is enabled in this release.
