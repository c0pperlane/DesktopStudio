[CmdletBinding()]
param([string]$Bin=(Join-Path $PSScriptRoot 'bin'))
$ErrorActionPreference='Stop';$Bin=[IO.Path]::GetFullPath($Bin)
$testDir=Join-Path $env:TEMP ('studio-verification-'+[guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($testDir)
function Test-App([string]$Exe,[string[]]$Arguments,[int]$TimeoutMs=180000){
    $path=Join-Path $Bin $Exe
    $out=Join-Path $testDir ($Exe+'.out');$err=Join-Path $testDir ($Exe+'.err')
    $p=Start-Process -FilePath $path -ArgumentList $Arguments -PassThru -WindowStyle Hidden -RedirectStandardOutput $out -RedirectStandardError $err
    [void]$p.Handle
    if(!$p.WaitForExit($TimeoutMs)){$p.Kill();throw "$Exe timed out"}
    $p.Refresh()
    $messages=[string]::Concat([IO.File]::ReadAllText($out),[IO.File]::ReadAllText($err))
    if($p.ExitCode -ne 0){throw "$Exe exited $($p.ExitCode). $messages"}
    Write-Output ("PASS   "+$Exe+" "+($Arguments -join ' ')+" "+$messages.Trim())
}
try{
    # Every executable carries the build version from version.txt.
    $versionFile=Join-Path $Bin 'version.txt'
    if(Test-Path -LiteralPath $versionFile){
        $expected=[Version]([IO.File]::ReadAllText($versionFile).Trim())
        foreach($exe in 'Runtime.exe','StudioBackdrop.dll','DesktopStudioTray.dll','LidFold.exe','Studio.exe','Panels.exe','Addons.exe','Media.exe','ShellSettings.exe','SafeStart.exe','QmlHost.exe','QmlHostWmHelper.exe','qt\QmlHostCore.exe','qt\ds-shim.exe'){
            $path=Join-Path $Bin $exe;if(!(Test-Path -LiteralPath $path)){continue}
            $info=(Get-Item -LiteralPath $path).VersionInfo
            $actual=New-Object Version($info.FileMajorPart,$info.FileMinorPart,$info.FileBuildPart,$info.FilePrivatePart)
            if($actual -ne $expected){throw "$exe carries version $actual, expected $expected from version.txt."}
        }
        Write-Output "PASS   every executable carries version $expected"
    }
    $wmHelper=Join-Path $Bin 'QmlHostWmHelper.exe'
    if(!(Test-Path -LiteralPath $wmHelper)){throw "QmlHostWmHelper.exe missing from $Bin."}
    $fs=[IO.File]::OpenRead($wmHelper)
    try{
        $br=New-Object IO.BinaryReader($fs)
        if($br.ReadUInt16() -ne 0x5A4D){throw "QmlHostWmHelper.exe is not a valid MZ executable."}
        $fs.Position=0x3C;$pe=$br.ReadInt32();$fs.Position=$pe
        if($br.ReadUInt32() -ne 0x00004550){throw "QmlHostWmHelper.exe has no PE signature."}
        $fs.Position=$pe+24;$magic=$br.ReadUInt16()
        if($magic -ne 0x010B -and $magic -ne 0x020B){throw "QmlHostWmHelper.exe has unknown PE magic $magic."}
        $fs.Position=$pe+24+68;$subsys=$br.ReadUInt16()
        if($subsys -ne 2){throw "QmlHostWmHelper.exe has PE Subsystem $subsys, expected 2 (IMAGE_SUBSYSTEM_WINDOWS_GUI)."}
    }finally{$fs.Dispose()}
    Write-Output 'PASS   QmlHostWmHelper.exe uses IMAGE_SUBSYSTEM_WINDOWS_GUI (Subsystem=2)'
    $report=Join-Path $testDir 'studio.txt'
    Test-App 'Studio.exe' @('--self-test','--report',('"'+$report+'"'))
    if(!(Test-Path $report) -or (Get-Content $report -Raw) -notmatch '^PASS'){throw 'Studio did not report success.'}
    Test-App 'Runtime.exe' @('--self-test')
    $acceptance=Join-Path $testDir 'runtime'
    [void][IO.Directory]::CreateDirectory($acceptance)
    Test-App 'Runtime.exe' @('--acceptance',('"'+$acceptance+'"'))
    $metrics=Get-Content -Raw -LiteralPath (Join-Path $acceptance 'runtime-acceptance.json')
    Write-Output ("       "+$metrics)
    Test-App 'LidFold.exe' @('--self-test')
    Test-App 'Media.exe' @('--self-test')
    Test-App 'ShellSettings.exe' @('--self-test')
    Test-App 'Panels.exe' @('--self-test')
    # QML shells: unit checks, then offscreen renders of the bundled samples (bin\qt\samples). The pinned
    # caelestia/end_4 fixtures exist only in a dev checkout (qmlhost\.fixtures) and are skipped here.
    if($true){
        $qmlReport=Join-Path $testDir 'qmlhost.txt'
        $qmlFixtures=$env:QMLHOST_FIXTURES;Remove-Item Env:\QMLHOST_FIXTURES -ErrorAction SilentlyContinue
        try{
            $qmlOut=Test-App 'QmlHost.exe' @('--self-test','--report',('"'+$qmlReport+'"'))
            if(!(Test-Path $qmlReport) -or (Get-Content $qmlReport -Raw) -notmatch '(?m)^0 failed'){throw 'QmlHost did not report success.'}
            Write-Output ('PASS   QmlHost.exe --self-test '+((Get-Content $qmlReport | Select-Object -Last 1)))
            $qmlAcceptance=Join-Path $testDir 'qmlhost'
            [void][IO.Directory]::CreateDirectory($qmlAcceptance)
            $qmlOut=Test-App 'QmlHost.exe' @('--acceptance',('"'+$qmlAcceptance+'"'))
            $qmlCases=@((Get-Content -Raw -LiteralPath (Join-Path $qmlAcceptance 'qmlhost-acceptance.json') | ConvertFrom-Json).cases)
            if(!$qmlCases.Count -or @($qmlCases | Where-Object { !$_.pass }).Count){throw 'QmlHost acceptance has failing or no cases.'}
            Write-Output ('PASS   QmlHost.exe --acceptance '+(($qmlCases | ForEach-Object name) -join ', '))
        }finally{if($qmlFixtures){$env:QMLHOST_FIXTURES=$qmlFixtures}}
    }
    $windowsPowerShell=Join-Path $env:WINDIR 'System32\WindowsPowerShell\v1.0\powershell.exe'
    & $windowsPowerShell -NoProfile -ExecutionPolicy RemoteSigned -File (Join-Path $PSScriptRoot 'panels\identity\test.ps1') -OutDir $Bin
    if($LASTEXITCODE){throw 'Panel identity package or registration fixtures failed.'}
    Test-App 'Addons.exe' @('--verify')
    Test-App 'Addons.exe' @('--self-test')
    $result=& (Join-Path $Bin 'sdk\ds.ps1') preview (Join-Path $Bin 'sdk\isolated') -Wasmtime (Join-Path $Bin 'wasmtime.exe')
    if(($result | ConvertFrom-Json).text -ne '60 min'){throw 'WASM fixture did not return 60 min.'}
    Write-Output 'PASS   isolated SDK preview'
}finally{
    if([IO.Path]::GetFullPath($testDir).StartsWith([IO.Path]::GetFullPath($env:TEMP)+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)){
        Remove-Item -LiteralPath $testDir -Recurse -Force
    }
}

