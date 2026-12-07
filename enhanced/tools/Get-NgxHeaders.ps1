# Official NVIDIA NGX SDK headers, pinned manifest avoids anonymous REST API quota.
param([Parameter(Mandatory)][string]$Destination,[string]$Tag='v310.9.16')
$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
if ($Tag -ne 'v310.9.16') { throw 'Update the pinned header manifest before changing SDK version' }
New-Item -ItemType Directory -Force -Path $Destination | Out-Null
$headers=@(
    'nvsdk_ngx.h'
    'nvsdk_ngx_defs.h'
    'nvsdk_ngx_defs_dlssd.h'
    'nvsdk_ngx_defs_dlssg.h'
    'nvsdk_ngx_defs_vk.h'
    'nvsdk_ngx_helpers.h'
    'nvsdk_ngx_helpers_cuda.h'
    'nvsdk_ngx_helpers_d3d.h'
    'nvsdk_ngx_helpers_dlssd.h'
    'nvsdk_ngx_helpers_dlssd_cuda.h'
    'nvsdk_ngx_helpers_dlssd_d3d.h'
    'nvsdk_ngx_helpers_dlssd_vk.h'
    'nvsdk_ngx_helpers_dlssg.h'
    'nvsdk_ngx_helpers_dlssg_d3d.h'
    'nvsdk_ngx_helpers_dlssg_vk.h'
    'nvsdk_ngx_helpers_vk.h'
    'nvsdk_ngx_loader.h'
    'nvsdk_ngx_params.h'
    'nvsdk_ngx_params_dlssd.h'
    'nvsdk_ngx_params_dlssg.h'
    'nvsdk_ngx_standalone_common.h'
    'nvsdk_ngx_standalone_cuda.h'
    'nvsdk_ngx_vk.h'
)
foreach ($name in $headers) {
    Invoke-WebRequest "https://raw.githubusercontent.com/NVIDIA/DLSS/$Tag/include/$name" -OutFile (Join-Path $Destination $name) -MaximumRetryCount 3 -RetryIntervalSec 2
}
Write-Host "Downloaded $($headers.Count) official NGX headers ($Tag)."
