#requires -Version 7.0
param(
    [ValidatePattern('^v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(-beta\.[1-9]\d*)?$')]
    [string]$Version='v0.0.0',
    [string]$Cache
)
$ErrorActionPreference='Stop'
$repo=Split-Path -Parent $PSScriptRoot
$out=Join-Path $repo 'bin'
if (!$Cache) { $Cache=Join-Path $out 'native-cache' }
$Cache=[IO.Path]::GetFullPath($Cache)
$obj=Join-Path $Cache 'obj'
[void][IO.Directory]::CreateDirectory($obj)
[void][IO.Directory]::CreateDirectory($out)

. "$PSScriptRoot\dependencies.ps1"
. "$PSScriptRoot\resources.ps1"

$opts = $cpp + @('-DUNICODE','-D_UNICODE','-DNOMINMAX','-D_WIN32_WINNT=0x0A00','-DWINVER=0x0A00',
    '-Wall','-Wextra','-Wno-missing-field-initializers','-include',"$obj\version.h",'-c')
$units = @('hosts','files','library','diff','updates','ui','editor','panels','settings','main')
$src=$PSScriptRoot
$units + @('library-test','tests') | ForEach-Object -Parallel {
    $options=$using:opts
    if ($_ -in 'library-test','tests') { $options+='-DHOSTSDOCK_TEST' }
    $unit=$_ -replace '-test$',''
    $file=Join-Path $using:src "$unit.cpp"
    $target=Join-Path $using:obj "$_.o"
    & $using:cxx @options $file -o $target
    if ($LASTEXITCODE) { throw "编译失败：$unit" }
} -ThrottleLimit 5
$libs = @($static,'-static','-municode','-Wl,--gc-sections,--icf=safe','-s','-lcomctl32','-lcomdlg32','-lgdi32','-luser32',
    '-limm32','-lole32','-luuid','-loleaut32','-ladvapi32','-lshell32','-lws2_32','-lbcrypt','-lcrypt32','-lwinhttp','-ldwmapi','-luxtheme')
$testObjects=@('hosts','files','library-test','diff','updates','tests') | ForEach-Object { Join-Path $obj "$_.o" }
& $cxx @testObjects @libs -o "$obj\checks.exe"
if ($LASTEXITCODE) { throw '原生测试链接失败' }
& "$obj\checks.exe" $Cache
if ($LASTEXITCODE) { throw '原生测试失败' }

$name="HostsDock-$Version-win-x64.exe"
$target=Join-Path $out $name
$objects=$units | ForEach-Object { Join-Path $obj "$_.o" }
& $cxx @objects "$obj\resources.o" @libs -mwindows -o $target
if ($LASTEXITCODE) { throw '原生程序链接失败' }
& $target --check | Out-Null
if ($LASTEXITCODE) { throw '程序内嵌资源自检失败' }
$hash=(Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLowerInvariant()
[IO.File]::WriteAllText("$target.sha256","$hash  $name"+[char]10)
Write-Output $target
