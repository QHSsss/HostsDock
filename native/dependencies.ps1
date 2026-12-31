# 便携编译器与静态库只进入构建目录，不安装全局工具，也不随应用分发。
function Get-NativeSource([string]$Name, [string]$Url, [string]$Hash, [string]$Folder) {
    $archive = Join-Path $Cache "$Name.zip"
    if (!(Test-Path -LiteralPath $archive)) {
        $part = "$archive.$([Guid]::NewGuid().ToString('N')).part"
        curl.exe --fail --silent --show-error --location --proto '=https' --proto-redir '=https' --retry 2 --connect-timeout 25 --max-time 600 -o $part $Url
        if ($LASTEXITCODE -or (Get-FileHash -LiteralPath $part -Algorithm SHA256).Hash -ne $Hash) { throw "下载或校验失败：$Name" }
        [IO.File]::Move($part, $archive)
    } elseif ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $Hash) {
        throw "缓存校验失败，请检查 $archive"
    }
    $base = Join-Path $Cache $Hash.Substring(0,16)
    if (!(Test-Path -LiteralPath (Join-Path $base $Folder))) {
        $extract = Join-Path $Cache ([Guid]::NewGuid().ToString('N'))
        [void][IO.Directory]::CreateDirectory($extract)
        tar.exe -xf $archive -C $extract
        if ($LASTEXITCODE -or !(Test-Path -LiteralPath (Join-Path $extract $Folder))) { throw "解包失败：$Name" }
        [IO.Directory]::Move($extract, $base)
    }
    return Join-Path $base $Folder
}

[void][IO.Directory]::CreateDirectory($Cache)
$toolName = 'llvm-mingw-20261215-ucrt-x86_64'
$tool = Get-NativeSource $toolName "https://github.com/mstorsjo/llvm-mingw/releases/download/20261215/$toolName.zip" '3a8a99a53ba23f48e8f9c41214e3170a97aeb1b0b7d9dd2eb4e2c514669a2797' $toolName
$sci = Get-NativeSource 'scintilla570' 'https://www.scintilla.org/scintilla570.zip' '3c295e5d84694b35e5cb7094b78fad617fcc0287390935e381ec2b66d09bb32e' 'scintilla'
$json = Get-NativeSource 'yyjson-0.13.0' 'https://codeload.github.com/ibireme/yyjson/zip/refs/tags/0.13.0' 'fe8e0136947cf0066794a602ffc25cb50fce0ec756b1458a8225ab12ae557f6b' 'yyjson-0.13.0'
$prefix = Join-Path $tool 'bin\x86_64-w64-mingw32-'
$cxx = $prefix + 'clang++.exe'
$flags = @('-Oz','-flto=thin','-ffunction-sections','-fdata-sections','-DNDEBUG')
$cpp = $flags + @('-std=c++20',"-I$sci\include","-I$json\src")
$lib = Join-Path $Cache 'native-23.1.8-sci570-yy013'
[void][IO.Directory]::CreateDirectory($lib)
$static = Join-Path $lib 'libeditor.a'
if (!(Test-Path -LiteralPath $static)) {
    # 静态注册窗口类，不需要 ScintillaDLL 的动态库入口。
    $files = @(Get-ChildItem -LiteralPath "$sci\src","$sci\win32" -Filter '*.cxx' -File | Where-Object Name -ne 'ScintillaDLL.cxx')
    $argsCpp = $cpp + @('-DNO_CXX11_REGEX',"-I$sci\src",'-c')
    $files | ForEach-Object -Parallel {
        $obj = Join-Path $using:lib ($_.BaseName + '.o')
        $opts = $using:argsCpp
        & $using:cxx @opts $_.FullName -o $obj
        if ($LASTEXITCODE) { throw "编辑器编译失败：$($_.Name)" }
    } -ThrottleLimit 5
    $objects = @($files | ForEach-Object {Join-Path $lib ($_.BaseName + '.o')})
    $jsonObj = Join-Path $lib 'yyjson.o'
    & ($prefix + 'clang.exe') @flags -DYYJSON_DISABLE_NON_STANDARD -c "$json\src\yyjson.c" -o $jsonObj
    if ($LASTEXITCODE) { throw '配置解析库编译失败' }
    $pending = Join-Path $lib ("editor-" + [Guid]::NewGuid().ToString('N') + '.a')
    & ($prefix + 'llvm-ar.exe') rcs $pending @objects $jsonObj
    if ($LASTEXITCODE) { throw '静态库创建失败' }
    [IO.File]::Move($pending,$static)
}
