# Payback Enhanced SDR — alpha 0.1

Independent native SDR add-on, not a modified RenoDX binary. No HDR swapchain upgrades, colorspace calls, tonemapper replacement, or output resource-format changes. The game retains its native SDR tone mapper.

## Installation and first capture

Install ReShade 6.8 full add-on support. Back up and temporarily move RenoDX and the earlier NFSPaybackRenderProbe.addon64 outside the game directory. Copy NFSPaybackEnhancedSDR.addon64 next to NeedForSpeedPayback.exe. Windows HDR off, TAA/TXAA enabled, native resolution scale. Leave Evolution Works installed for your normal configuration, but record whether it is present.

Open ReShade's Payback Enhanced SDR panel. Native controls are opt-in; unmatched shader identities leave their controls disabled. Grain and stock TAA sharpening target zero by default when enabled; AO remains at stock. The exact SHA-256 identities are verified against our Heat captures, not yet Payback. Native controls only execute when exact identity and expected bound constant window are present; grain also checks output view format and LUT type.

For the baseline, leave native controls disabled. Capture daylight driving, night driving, and garage separately. ZIP PaybackRenderTrace and ReShade.log. Capture may briefly stutter due to GPU constant-buffer readbacks. Do not install the Heat add-ons alongside this build.

Bloom, chromatic aberration, Rockport, Clarity sharpening, Vector Motion Blur, DLAA/DLSS, camera controls and improved AO sampling are pending actual Payback shader or camera mapping. No unsupported controls are exposed as working features.

No third-party Payback RenoDX shaders or binary are bundled.