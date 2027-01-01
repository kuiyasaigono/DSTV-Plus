param(
    [string]$DevkitPro='C:\devkitPro',
    [string]$Python='python.exe',
    [string]$Makerom='makerom.exe'
)
$ErrorActionPreference='Stop'
function Invoke-DstvBuild {
    param([string]$Program,[string[]]$Options)
    & $Program @Options
    if($LASTEXITCODE -ne 0){throw "Build step failed ($LASTEXITCODE) $Program"}
}
$maker=(Get-Command $Makerom).Source
$py=(Get-Command $Python).Source
$arm=Join-Path $DevkitPro 'devkitARM\bin'
$calico=Join-Path $DevkitPro 'calico'
$libnds=Join-Path $DevkitPro 'libnds'
$ndstool=Join-Path $DevkitPro 'tools\bin\ndstool.exe'
$gcc=Join-Path $arm 'arm-none-eabi-gcc.exe'
$cpu=@('-march=armv5te','-mtune=arm946e-s','-mthumb')
$build=Join-Path $PSScriptRoot 'build'
New-Item -ItemType Directory -Path $build -Force | Out-Null
Push-Location $build
try {
    $env:PYTHONUTF8='1'
    Invoke-DstvBuild $py @('../source/ui.py')
    Invoke-DstvBuild $py @('../tools/card_pack.py')
    Invoke-DstvBuild (Join-Path $arm 'arm-none-eabi-objcopy.exe') @('-I','binary','-O','elf32-littlearm','-B','arm','--set-section-alignment','.data=4','--rename-section','.data=.rodata,alloc,load,readonly,data,contents','caption.bin','caption.o')
    foreach($unit in 'diag','main','slot','player','audio','captions','avsync','record','schedule','guide','replay'){
        $unitCpu=$cpu
        $opt=if($unit -in 'schedule','diag'){'-Os'}else{'-O2'}
        if($unit -in 'record','replay','main'){$unitCpu=$cpu[0..1]+@('-marm')}
        Invoke-DstvBuild $gcc ($unitCpu+@('-D__NDS__','-DARM9',"-I$calico/include","-I$libnds/include",'-I.',$opt,'-fdata-sections','-ffunction-sections','-Wall','-Wextra','-Werror','-c',"../source/$unit.c",'-o',"$unit.o"))
    }
    Invoke-DstvBuild $gcc ($cpu+@("-L$calico/lib","-L$libnds/lib","-specs=$calico/share/ds9.specs",'-o','logger.elf','main.o','diag.o','slot.o','player.o','audio.o','captions.o','avsync.o','record.o','schedule.o','guide.o','replay.o','caption.o','-lfat','-lnds9','-lcalico_ds9'))
    Invoke-DstvBuild $ndstool @('-c','DSTV-Plus.srl','-9','logger.elf','-7',"$calico/bin/ds7_maine.elf",'-b','icon.bmp','DSTV+;Live TV 1.21;Homebrew','-g','HV8J','00','DSTVPLUS','21','-u','00030004','-z','80040000','-a','00000128')
    Invoke-DstvBuild $maker @('-f','cia','-srl','DSTV-Plus.srl','-o','DSTV-Plus.cia','-target','t')
    Get-FileHash -Algorithm SHA256 -LiteralPath 'DSTV-Plus.cia'
} finally { Pop-Location }


