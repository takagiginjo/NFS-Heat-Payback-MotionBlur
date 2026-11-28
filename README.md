# NFS Heat / Payback shader lab

Read-only ReShade 6.8.0 DX11 shader probe v0.1. Heat first; Payback second. No shader replacements or game memory patches in this build.

## Build
Create a private GitHub repository, upload all files (including `.github/workflows/Build.yml`) and run Build NFS Shader Probe. Download its artifact. Install ReShade with full add-on support for DirectX 10/11/12 in the game's executable directory; place the addon64 alongside ReShade. Test offline/single player only. Remove the add-on to uninstall.

## Capture
Launch Heat. The probe automatically dumps unique DXBC shaders with stage, CRC32 and byte size in filenames, plus D3DDisassemble assembly when supported. In ReShade open the NFS Shader Probe overlay, select Stationary, close overlay, wait 10–20 seconds; repeat High speed and Camera rotation. If the game exposes a motion blur toggle, capture Blur off and Blur on separately. Stop and save. Exit. Zip the entire `%LOCALAPPDATA%\NFSShaderProbe\<game executable>` folder and include ReShade.log. Delete or archive the old capture folder before a fresh run. Binding counts are not draw counts and do not establish a shader's purpose. The probe is DX11-only and cannot guarantee capture of shaders created before it loads. It does not patch anything. Payback shaders must be captured and validated separately; identical engine family does not guarantee binary compatibility.
