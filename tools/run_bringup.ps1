param(
    [Parameter(Mandatory=$true)][string]$ProfileRoot,
    [Parameter(Mandatory=$true)][string]$Emulator,
    [Parameter(Mandatory=$true)][string]$Vpk,
    [Parameter(Mandatory=$true)][string]$Iso,
    [string]$ShaderCompiler='',
    [ValidateRange(10,120)][int]$TimeoutSeconds=45
)
$ErrorActionPreference='Stop'
$profile=[IO.Path]::GetFullPath($ProfileRoot)
if(Test-Path -LiteralPath $profile){throw 'Use a new isolated profile; preserve previous evidence'}
$sourceRunner=(Resolve-Path -LiteralPath $Emulator).ProviderPath
$sourceDir=Split-Path -Parent $sourceRunner
$sourceConfig=Join-Path $sourceDir 'config.yml'
$configBefore=(Get-FileHash -LiteralPath $sourceConfig).Hash
$runner=Join-Path $profile 'runner';$pref=Join-Path $profile 'pref'
$data=Join-Path $pref 'ux0/data/SMBITA';$app=Join-Path $pref 'ux0/app/SMBITA001'
foreach($folder in @($runner,$data,$app)){New-Item -ItemType Directory -Path $folder -Force | Out-Null}
Get-ChildItem -LiteralPath $sourceDir -File | Where-Object {$_.Extension -eq '.dll' -or $_.Name -eq 'Vita3K.exe'} |
    ForEach-Object {Copy-Item -LiteralPath $_.FullName -Destination $runner}
foreach($name in @('data','plugins','shaders-builtin','translations')){
    $source=Join-Path $sourceDir $name
    if(Test-Path -LiteralPath $source){Copy-Item -LiteralPath $source -Destination $runner -Recurse}
}
$config=Join-Path $runner 'config.yml'
$text=[IO.File]::ReadAllText($sourceConfig)
$text=$text -replace '(?m)^pref-path:.*$',('pref-path: '+($pref -replace '\\','/')+'/')
$text=$text -replace '(?m)^audio-volume:.*$','audio-volume: 0'
$text=$text -replace '(?m)^discord-rich-presence:.*$','discord-rich-presence: false'
$text=$text -replace '(?m)^enable-cheats:.*$','enable-cheats: false'
$text=$text -replace '(?m)^validation-layer:.*$','validation-layer: false'
if($ShaderCompiler){
    # Pixel assertions require real GPU->guest surface visibility and completed
    # pipelines. Never inherit performance shortcuts from the user's profile.
    $text=$text -replace '(?m)^disable-surface-sync:.*$','disable-surface-sync: false'
    $text=$text -replace '(?m)^async-pipeline-compilation:.*$','async-pipeline-compilation: false'
    $text=$text -replace '(?m)^high-accuracy:.*$','high-accuracy: true'
    $text=$text -replace '(?m)^memory-mapping:.*$','memory-mapping: double-buffer'
}
[IO.File]::WriteAllText($config,$text)
Add-Type -AssemblyName System.IO.Compression.FileSystem
$packagePath=(Resolve-Path -LiteralPath $Vpk).ProviderPath
$package=[IO.Compression.ZipFile]::OpenRead($packagePath)
try{
    $names=@($package.Entries | ForEach-Object FullName | Sort-Object)
    if(($names -join '|') -ne 'eboot.bin|sce_sys/param.sfo'){throw 'Code-only bring-up package required'}
}finally{$package.Dispose()}
[IO.Compression.ZipFile]::ExtractToDirectory($packagePath,$app)
if($ShaderCompiler){
    $compiler=(Resolve-Path -LiteralPath $ShaderCompiler).ProviderPath
    if((Split-Path -Leaf $compiler) -ne 'libshacccg.suprx'){throw 'Expected a local shader compiler module'}
    $moduleDir=Join-Path $pref 'ur0/data';New-Item -ItemType Directory -Path $moduleDir -Force | Out-Null
    Copy-Item -LiteralPath $compiler -Destination (Join-Path $moduleDir 'libshacccg.suprx')
}
# A local hard link avoids a second 1.4GB disc copy. The native diagnostic opens
# this input read-only; it never extracts or writes game assets or saves.
$isoPath=(Resolve-Path -LiteralPath $Iso).ProviderPath
New-Item -ItemType HardLink -Path (Join-Path $data 'game.iso') -Value $isoPath | Out-Null
$binary=Join-Path $runner 'Vita3K.exe';$process=$null;$passed=$false
try{
    $process=Start-Process -FilePath $binary -ArgumentList @('--frontend','sdl','--config-location',('"'+$config+'"'),'--keep-config','--installed-path','SMBITA001','--log-level','3') -WorkingDirectory $runner -WindowStyle Hidden -RedirectStandardOutput (Join-Path $profile 'stdout.txt') -RedirectStandardError (Join-Path $profile 'stderr.txt') -PassThru
    $process.PriorityClass='BelowNormal'
    $process.Id | Set-Content -LiteralPath (Join-Path $profile 'run-pid.txt')
    $deadline=(Get-Date).AddSeconds($TimeoutSeconds)
    while((Get-Date) -lt $deadline){
        $log=Join-Path $data 'boot.log'
        $canRead=$true
        if(Test-Path -LiteralPath $log){
            try{$body=[IO.File]::ReadAllText($log)}catch [IO.IOException]{$body='';$canRead=$false}
            if($body -match 'SMBITA diagnostic complete status=0' -and $body -match 'disc compatibility=GM2E8P disc0 revision0' -and $body -match 'translated GameCube RAM check passed' -and $body -match 'core arithmetic/stick check passed'){$passed=$true;break}
        }
        $process.Refresh();if($process.HasExited -and $canRead){break}
        Start-Sleep -Milliseconds 250
    }
    $configAfter=(Get-FileHash -LiteralPath $sourceConfig).Hash
    @{scope='Native bring-up execution, not gameplay/rendering/performance';passed=$passed;pid=$process.Id;
        ebootSha256=(Get-FileHash -LiteralPath (Join-Path $app 'eboot.bin')).Hash;
        emulatorSha256=(Get-FileHash -LiteralPath $binary).Hash;
        normalConfigBefore=$configBefore;normalConfigAfter=$configAfter} |
        ConvertTo-Json | Set-Content -LiteralPath (Join-Path $profile 'run.json')
    if($configAfter -ne $configBefore){throw 'Normal emulator configuration changed'}
    if(-not $passed){throw 'Native bring-up did not pass; inspect preserved isolated logs'}
    Write-Output "SMBITA native core bring-up passed: $profile"
}finally{
    if($process){$process.Refresh();if(-not $process.HasExited -and $process.Path -eq $binary){Stop-Process -Id $process.Id;$process.WaitForExit()}}
}
