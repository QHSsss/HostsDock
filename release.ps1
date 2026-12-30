param(
    [Parameter(Mandatory, Position = 0)]
    [string]$Tag
)
$ErrorActionPreference = 'Stop'
if ($Tag -cnotmatch '^v(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(-beta\.[1-9]\d*)?\z') {
    throw '请输入版本标签，例如 v1.2.3 或 v1.2.3-beta.1'
}
Push-Location -LiteralPath $PSScriptRoot
try {
    $remote = @(git remote get-url --push --all origin)
    if ($LASTEXITCODE -ne 0 -or $remote.Count -ne 1 -or $remote[0] -cnotmatch '^https://github\.com/([A-Za-z0-9-]+)/([A-Za-z0-9_.-]+?)(?:\.git)?$') {
        throw '仅支持指向单个 GitHub 仓库的 HTTPS 地址'
    }
    $owner, $repo = $Matches[1], $Matches[2]
    $api = "https://api.github.com/repos/$owner/$repo"
    $gitAccount = "credential.https://github.com.username=$owner"
    $ref = "refs/tags/$Tag"
    $refs = git -c $gitAccount ls-remote --refs origin refs/heads/main $ref
    if ($LASTEXITCODE -ne 0) { throw '读取远端标签失败' }
    $remoteTag = $refs | Where-Object { $_.EndsWith("`t$ref") }
    $localTag = git tag --list $Tag
    if ($LASTEXITCODE -ne 0) { throw '读取本地标签失败' }
    if (!$localTag) {
        if ($remoteTag) { throw '远端已有此版本，请先执行 git fetch origin --tags 获取原标签' }
        $head = git rev-parse --verify HEAD
        if ($LASTEXITCODE -ne 0) { throw '当前没有可发布的提交' }
        $changes = git status --porcelain
        if ($LASTEXITCODE -ne 0 -or $changes) { throw '检测到未提交的改动，请先核对工作区' }
        if ($Tag -notlike '*-beta.*' -and $refs -cnotcontains "$head`trefs/heads/main") {
            throw '新建正式版标签前请将当前提交合入并推送至 main'
        }
        git tag $Tag $head
        if ($LASTEXITCODE -ne 0) { throw '创建版本标签失败' }
    }
    $object = git rev-parse --verify $ref
    if ($LASTEXITCODE -ne 0 -or ($remoteTag -and $remoteTag -cne "$object`t$ref")) {
        throw '本地和远端标签不一致，已停止发布'
    }
    if (!$remoteTag) {
        git -c $gitAccount push origin $ref
        if ($LASTEXITCODE -ne 0) { throw '推送标签失败，未发起构建' }
        # 给平台留出登记推送事件的时间。两个入口在云端共用同一把版本锁。
        Start-Sleep -Seconds 8
    }
    $headers = @{ Accept = 'application/vnd.github+json'; 'User-Agent' = 'HostsDock-release'; 'X-GitHub-Api-Version' = '2026-03-10' }
    try {
        $runs = Invoke-RestMethod -Uri "$api/actions/workflows/build.yml/runs?branch=$Tag&per_page=10" -Headers $headers -TimeoutSec 25
        $run = $runs.workflow_runs | Where-Object {
            $_.event -in 'push','create' -and ($_.status -ne 'completed' -or $_.conclusion -eq 'success')
        } | Select-Object -First 1
        if ($run) { Write-Output $run.html_url; return }
    } catch {
        # 匿名查询遇到调用限额时，继续使用已登录账号补发，由云端核对是否重复。
        if ([int]$_.Exception.Response.StatusCode -notin 403,429) { throw }
    }
    # 仅在没有标签任务时向 Git 凭据管理器申请仓库所有者的现有登录。凭据只在本进程使用。
    $account = "protocol=https`nhost=github.com`nusername=$owner`n`n" | git -c credential.interactive=false credential-manager get | ConvertFrom-StringData
    if ($LASTEXITCODE -ne 0 -or !$account.password -or $account.username -ine $owner) {
        throw '未找到仓库所有者的 GitHub 登录。可在构建与发布工作流中选择 main 并填写已推送的标签。'
    }
    $headers.Authorization = "Bearer $($account.password)"
    $data = @{ ref = 'main'; inputs = @{ release_tag = $Tag } } | ConvertTo-Json
    $result = Invoke-RestMethod -Uri "$api/actions/workflows/build.yml/dispatches" -Headers $headers -Method Post -ContentType 'application/json' -Body $data -MaximumRedirection 0 -TimeoutSec 30
    Write-Output $result.html_url
} finally {
    Pop-Location
}
