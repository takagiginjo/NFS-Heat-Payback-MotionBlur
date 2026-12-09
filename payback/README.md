# Payback Enhanced SDR — alpha 0.2

Independent native SDR add-on; no RenoDX shader assets, HDR hooks, swapchain format changes, or tonemapper replacement. Install ReShade 6.8 full add-on support. Remove RenoDX and the earlier probe from the game directory for baseline testing. Replace NFSPaybackEnhancedSDR.addon64 with this build. Keep TAA enabled and resolution scale at 100%.

The native controls are now mapped against the original Payback capture:
- Post-TAA sharpening: CS E99E4AE2, CB0[22].w, default 0%. This scales the display sharpening coefficient (3.5 times the parameter) after the unsharpened temporal history store.
- Grain: PS 17302841, CB0[1].xyz, default 0%; bloom: same shader CB0[7].xyz, default 100%. Original LUT, tonemapping and distortion untouched.
- AO intensity: CS 1F594247, CB0[3].x, default 100%, scales AO exponent. AO radius and higher resolution are not implemented.
- Optional Vector Motion Blur: PS C3C044E3, exact captured hash and view/constant-window checks. Heat-derived centered motion-vector sampling, 32 taps, shutter 50%, rejection 50%, optional silhouette and bright-trail protection at 0%. Shutter zero disables blur while replacement is enabled; disabling VMB restores stock. Experimental, not gameplay validated.

Turn on Enable verified native controls and compare at 0 vs 100% sharpening and grain. Independently enable VMB and compare at shutter 0/50/100. Check applied and skipped counters. Capture baseline with both overrides off; if a shader changes it remains stock. Send ReShade.log and new screenshots/trace. Clarity sharpening, Rockport, CA, DLAA/DLSS, FOV and advanced AO are pending.

All original game shaders remain installed, and no original bytecode is distributed.