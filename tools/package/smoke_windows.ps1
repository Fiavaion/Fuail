<#
Checks an installed or unpacked copy of the program (FR-APP-05, NFR-PLAT-02 to 04):

    powershell -ExecutionPolicy Bypass -File smoke_windows.ps1 [-Folder "C:\Program Files\Fuail"] [-Project file.fuail]

Run it as the user who will use the program, not as an administrator. It exits with 0 when every
check passes. It leaves nothing behind but the compiled shaders the program keeps in
%LOCALAPPDATA%\fuail.
#>
param(
    [string]$Folder = "$env:ProgramFiles\Fuail",
    [string]$Project = ''
)
$ErrorActionPreference = 'Stop'
$script:failed = 0

function Write-Check([string]$Name, [bool]$Passed, [string]$Detail = '') {
    if (-not $Passed) { $script:failed++ }
    $mark = if ($Passed) { 'pass' } else { 'FAIL' }
    Write-Output ("{0}  {1}{2}" -f $mark, $Name, $(if ($Detail) { ": $Detail" }))
}

function Get-Fingerprint([string]$Path) {
    (Get-ChildItem -LiteralPath $Path -Recurse -File | Sort-Object FullName |
        ForEach-Object { "$($_.FullName) $((Get-FileHash -LiteralPath $_.FullName).Hash)" }) -join "`n"
}

# Runs a program to its end and gives its exit code and the addresses it was connected to.
function Invoke-Watched([string]$Program, [string[]]$Arguments, [string]$Log) {
    $quoted = $Arguments | ForEach-Object { '"' + $_ + '"' }
    $process = Start-Process -FilePath $Program -ArgumentList $quoted -PassThru -NoNewWindow `
        -RedirectStandardOutput $Log -RedirectStandardError "$Log.err"
    $null = $process.Handle # keeps the exit code readable
    $remote = @()
    while (-not $process.WaitForExit(200)) {
        $remote += Get-NetTCPConnection -OwningProcess $process.Id -ErrorAction SilentlyContinue |
            Where-Object { $_.State -ne 'Listen' } | ForEach-Object { $_.RemoteAddress }
    }
    @{ Code = $process.ExitCode; Remote = @($remote | Select-Object -Unique) }
}

$work = Join-Path ([IO.Path]::GetTempPath()) "fuail-smoke-$PID"
New-Item -ItemType Directory -Path $work | Out-Null
try {
    $identity = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    $admin = $identity.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    Write-Check 'run as a standard user' (-not $admin)

    $app = Join-Path $Folder 'fuail-app.exe'
    $cli = Join-Path $Folder 'fuail-cli.exe'
    foreach ($program in $app, $cli) { Write-Check "$program is there" (Test-Path -LiteralPath $program) }
    if ($script:failed -gt 0) { exit 1 }
    $before = Get-Fingerprint $Folder

    foreach ($language in 'en', 'ga') {
        $run = Invoke-Watched $app @('--lang', $language, '--smoke-test', '--profile', "$work\profile") "$work\app-$language.txt"
        $detail = "exit code $($run.Code)"
        if ($run.Code -eq 77) { $detail += ', no usable graphics card or display' }
        Write-Check "the app starts, draws and closes ($language)" ($run.Code -eq 0) $detail
        Write-Check "it connected to nothing ($language)" ($run.Remote.Count -eq 0) ($run.Remote -join ', ')
    }
    Write-Check 'settings are kept in the profile' (Test-Path -LiteralPath "$work\profile\settings.json")

    $picture = "$work\picture.png"
    $arguments = @('--screenshot', $picture, '--profile', "$work\profile")
    if ($Project) { $arguments += @('--open', $Project) }
    $run = Invoke-Watched $app $arguments "$work\picture.txt"
    Write-Check 'a picture of the window is saved' (($run.Code -eq 0) -and (Test-Path -LiteralPath $picture)) "exit code $($run.Code)"

    $run = Invoke-Watched $cli @('--help') "$work\cli.txt"
    Write-Check 'the command line answers' ($run.Code -eq 0) "exit code $($run.Code)"

    Write-Check 'nothing in the program folder changed' ($before -eq (Get-Fingerprint $Folder))
}
finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
if ($script:failed -gt 0) { Write-Output "$script:failed failed"; exit 1 }
Write-Output 'all passed'
