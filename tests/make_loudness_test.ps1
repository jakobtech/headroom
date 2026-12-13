# Builds and runs a measurement of the loudness equalization, with the real FxChain from src/headroom.cpp
# (or from another copy of it, to compare versions).
#   .\tests\make_loudness_test.ps1
#   .\tests\make_loudness_test.ps1 -Source C:\somewhere\headroom.cpp
param([string]$Source = (Join-Path $PSScriptRoot '..\src\headroom.cpp'))

$ErrorActionPreference = 'Stop'
$src = [IO.File]::ReadAllText($Source) -replace "`r`n", "`n"

function Get-Between([string]$start, [string]$end) {
    $a = $src.IndexOf($start)
    if ($a -lt 0) { throw "not found: $start" }
    $b = $src.IndexOf($end, $a)
    if ($b -lt 0) { throw "not found: $end" }
    return $src.Substring($a, $b - $a)
}

$state = Get-Between 'constexpr int EQ_MAX_BANDS = 31;' '// Presets. The built-in curves'
$loud = Get-Between 'constexpr int LOUD_PARAMS = 8;' 'bool LoudnessOnFor('
$chain = Get-Between 'struct Biquad {' '// --- application loopback capture'

$head = @'
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <unordered_map>
#include <vector>
#include <windows.h>

struct Settings { bool eqRangeCustom = false; int eqRangeDb = 12; } g_settings;
int ClampInt(int value, int minimum, int maximum) { return value < minimum ? minimum : value > maximum ? maximum : value; }
static std::unordered_map<std::wstring, std::wstring> g_store;
void Wh_GetStringValue(const wchar_t* name, wchar_t* out, size_t size) {
    auto found = g_store.find(name);
    std::wstring value = found == g_store.end() ? L"" : found->second;
    wcsncpy(out, value.c_str(), size - 1);
    out[size - 1] = 0;
}
void Wh_SetStringValue(const wchar_t* name, const wchar_t* value) { g_store[name] = value; }

'@

$middle = @'

struct DeviceGain { bool on = false; int tenths = 0; };
bool DeviceGainActive(const DeviceGain& gain) { return gain.on && gain.tenths != 0; }
struct FxSettings { float gain = 1.0f; EqualizerState eq; LoudnessState loudness; };

'@

$main = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'loudness_test_main.inc'))
$out = Join-Path $PSScriptRoot 'loudness_test.cpp'
[IO.File]::WriteAllText($out, $head + $state + "`n" + $loud + $middle + $chain + "`n" + $main)

$clang = $env:HEADROOM_CLANG
if (-not $clang) {
    $clang = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\MartinStorsjo.LLVM-MinGW.*\*\bin\clang++.exe" -ErrorAction SilentlyContinue |
             Sort-Object FullName -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $clang) { $clang = (Get-Command clang++).Source }
$exe = Join-Path ([IO.Path]::GetTempPath()) 'headroom_loudness_test.exe'
$defines = @()
if ($src.Contains('void NormalizeLoudCustom(')) { $defines += '-DHAS_SIMPLE_CUSTOM' }
& $clang -std=c++23 -O2 -target x86_64-w64-mingw32 -DUNICODE -D_UNICODE @defines -static $out -o $exe
if ($LASTEXITCODE -ne 0) { throw 'compiling the test failed' }
& $exe
