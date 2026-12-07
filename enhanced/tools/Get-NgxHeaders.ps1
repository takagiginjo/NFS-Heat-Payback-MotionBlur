# Downloads the NVIDIA NGX headers the bridge compiles against (NVIDIA/DLSS v310.9.16, include/).
# They are not vendored here: the DLSS SDK has its own license (https://github.com/NVIDIA/DLSS/blob/main/LICENSE.txt).
param([Parameter(Mandatory)][string]$Destination, [string]$Tag = 'v310.9.16')
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
New-Item -ItemType Directory -Force -Path $Destination | Out-Null
$list = Invoke-RestMethod "https://api.github.com/repos/NVIDIA/DLSS/contents/include?ref=$Tag" -UseBasicParsing
foreach ($f in $list | Where-Object { $_.name -like '*.h' }) {
    Invoke-WebRequest $f.download_url -OutFile (Join-Path $Destination $f.name) -UseBasicParsing
}
"NGX headers ($Tag): $(@($list).Count) files in $Destination"
