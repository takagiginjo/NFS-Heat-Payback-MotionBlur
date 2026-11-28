# NFS Heat Native Blur v0.1
Experimental DX11 ReShade addon, Heat only. Probe preserved on shader-probe-v0.1 branch.
Build via Actions; install NFSHeatNativeBlur.addon64 alongside full-addon ReShade 6.8. Remove probe addon before testing.
Exact CRC and size matches for two native blur shaders 55409C98 and AF5BCF70. Runtime D3DAssemble is undocumented and may reject disassembler syntax; failures retain stock shaders. Logs report assembly success/failure, not proof of game acceptance. Intensity and length both multiply the native tile velocity and magnitude (not independent controls yet); stock 100 x 100 bypasses replacement. Default 250 x 100. Native sample cap and rejection retained.
Optional reconstruction experiment clamps negative bicubic weights for EC9CDE5B before normalization. This is not confirmed native sharpening removal and defaults off. Film grain not identified or patched. Restart after changing settings. Payback not supported yet. No NGX calls.
