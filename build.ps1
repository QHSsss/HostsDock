param(
    [ValidatePattern('^v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(-beta\.[1-9]\d*)?$')]
    [string]$Version = 'v0.0.0',
    [switch]$LegacyWeb,
    [string]$NativeCache
)
$ErrorActionPreference = 'Stop'
if (!$LegacyWeb) {
    & "$PSScriptRoot/native/build.ps1" -Version $Version -Cache $NativeCache
    return
}
Push-Location -LiteralPath $PSScriptRoot
try {
    $env:CGO_ENABLED = '0'
    $env:GOARCH = 'amd64'
    $env:GOOS = 'windows'
    # 预览版保留完整标签，系统文件属性的版本字段只接受数字。
    $numeric = ($Version.Substring(1) -split '-')[0]
    $name = "HostsDock-$Version-win-x64.exe"
    npm.cmd --prefix frontend run build
    if ($LASTEXITCODE -ne 0) { throw '前端构建失败' }
    go tool go-winres make --arch amd64 --file-version $numeric --product-version $numeric
    if ($LASTEXITCODE -ne 0) { throw '写入图标或版本信息失败' }
    # 仅附带实际链接到程序中的模块许可，构建工具不会随软件分发。
    $modules = go list -deps -tags production -f '{{if and .Module (not .Module.Main)}}{{.Module.Path}} {{.Module.Version}}|{{.Module.Dir}}{{end}}' . | Sort-Object -Unique
    if ($LASTEXITCODE -ne 0) { throw '无法核对依赖许可' }
    $notices = foreach ($entry in @("HostsDock|$PSScriptRoot", "Go|$(go env GOROOT)") + $modules) {
        $label, $directory = $entry -split '\|', 2
        $license = Get-Content -LiteralPath (Join-Path $directory 'LICENSE') -Raw -Encoding utf8
        [Environment]::NewLine + $label + [Environment]::NewLine + $license
    }
    Add-Content -LiteralPath 'frontend/dist/licenses.txt' -Encoding utf8 -Value $notices
    go test -tags production ./...
    if ($LASTEXITCODE -ne 0) { throw '测试失败' }
    go build -trimpath -buildvcs=false -tags production -ldflags "-s -w -H windowsgui -X main.version=$Version" -o "bin/$name" .
    if ($LASTEXITCODE -ne 0) { throw '桌面程序构建失败' }
    $digest = (Get-FileHash -LiteralPath "bin/$name" -Algorithm SHA256).Hash.ToLowerInvariant()
    # 校验文件在 Windows 生成，随后交给 Linux 的 sha256sum 复核。
    Set-Content -LiteralPath "bin/$name.sha256" -Encoding ascii -NoNewline -Value "$digest  $name`n"
    Write-Output "bin/$name"
} finally {
    Pop-Location
}
