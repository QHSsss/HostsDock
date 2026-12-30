package main

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"strings"
	"time"

	"github.com/wailsapp/wails/v3/pkg/updater"
	"golang.org/x/mod/semver"
)

const releaseRepo = "QHSsss/HostsDock"

type UpdateInfo struct {
	Version string `json:"version"`
	Size    int64  `json:"size"`
}

type releaseSource struct {
	client *http.Client
}

func releaseClient() *http.Client {
	return &http.Client{
		Timeout: 2 * time.Minute,
		CheckRedirect: func(req *http.Request, via []*http.Request) error {
			// 只接受官方附件的加密跳转，禁止把更新请求转到任意下载站点。
			if len(via) < 5 && req.URL.Scheme == "https" && req.URL.User == nil {
				switch req.URL.Host {
				case "github.com", "release-assets.githubusercontent.com", "objects.githubusercontent.com":
					return nil
				}
			}
			return errors.New("更新地址跳转异常")
		},
	}
}

func (releaseSource) Name() string { return "github" }

func (src releaseSource) Check(ctx context.Context, current updater.CheckRequest) (*updater.Release, error) {
	local := "v" + strings.TrimPrefix(current.CurrentVersion, "v")
	if !semver.IsValid(local) || local == "v0.0.0" {
		return nil, errors.New("开发构建不支持就地更新，请使用正式版")
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, "https://api.github.com/repos/"+releaseRepo+"/releases/latest", nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("Accept", "application/vnd.github+json")
	req.Header.Set("X-GitHub-Api-Version", "2026-03-10")
	req.Header.Set("User-Agent", "HostsDock/"+local)
	resp, err := src.client.Do(req)
	if err != nil {
		return nil, errors.New("无法连接版本服务器，请检查网络后重试")
	}
	defer resp.Body.Close()
	switch resp.StatusCode {
	case http.StatusOK:
	case http.StatusTooManyRequests, http.StatusForbidden:
		return nil, errors.New("版本服务器限制访问，请稍后重试")
	default:
		return nil, fmt.Errorf("无法读取最新版本（%d），请稍后重试", resp.StatusCode)
	}
	var latest struct {
		Tag        string `json:"tag_name"`
		Draft      bool
		Prerelease bool
		Assets     []struct {
			Name, Digest, State string
			Size                int64
		}
	}
	if err := json.NewDecoder(io.LimitReader(resp.Body, 1<<20)).Decode(&latest); err != nil ||
		latest.Draft || latest.Prerelease || latest.Tag == "" || semver.Canonical(latest.Tag) != latest.Tag || semver.Prerelease(latest.Tag) != "" {
		return nil, errors.New("没有读到有效的正式版信息，请稍后重试")
	}
	if semver.Compare(latest.Tag, local) <= 0 {
		return nil, nil
	}

	// 固定项目、架构和文件名。校验值直接取自发布接口，不允许缺少校验值时继续安装。
	name := "HostsDock-" + latest.Tag + "-win-x64.exe"
	for _, asset := range latest.Assets {
		if asset.Name != name || asset.State != "uploaded" || current.Platform != "windows" || current.Arch != "amd64" {
			continue
		}
		sum, ok := strings.CutPrefix(asset.Digest, "sha256:")
		digest, err := hex.DecodeString(sum)
		if !ok || err != nil || len(digest) != sha256.Size || asset.Size <= 0 || asset.Size > 128<<20 {
			return nil, errors.New("新版安装包大小或校验信息无效，已停止更新")
		}
		return &updater.Release{
			Version:      strings.TrimPrefix(latest.Tag, "v"),
			Artifact:     updater.Artifact{Filename: name, Filetype: "exe", Size: asset.Size, Platform: current.Platform, Arch: current.Arch},
			Verification: &updater.Verification{DigestAlgo: "sha256", Digest: digest},
		}, nil
	}
	return nil, errors.New("新版安装包尚未发布完成，请稍后重试")
}

func (src releaseSource) Download(ctx context.Context, rel *updater.Release, dst io.Writer, progress func(int64, int64)) error {
	url := "https://github.com/" + releaseRepo + "/releases/download/v" + rel.Version + "/" + rel.Artifact.Filename
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, url, nil)
	if err != nil {
		return err
	}
	resp, err := src.client.Do(req)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	size := rel.Artifact.Size
	if resp.StatusCode != http.StatusOK || (resp.ContentLength >= 0 && resp.ContentLength != size) {
		return errors.New("未能获取完整的新版程序")
	}
	// 即使下载端没有提供长度，也不允许超出发布信息中的字节数。
	for written := int64(0); written < size; {
		n, err := io.CopyN(dst, resp.Body, min(128<<10, size-written))
		if err != nil {
			return err
		}
		written += n
		progress(written, size)
	}
	if _, err := io.CopyN(io.Discard, resp.Body, 1); err != io.EOF {
		return errors.New("安装包长度与发布信息不符")
	}
	return nil
}

func (s *Service) CheckForUpdate(ctx context.Context) (*UpdateInfo, error) {
	if !s.updateMu.TryLock() {
		return nil, errors.New("正在检查或安装更新")
	}
	defer s.updateMu.Unlock()
	s.offered = ""
	ctx, cancel := context.WithTimeout(ctx, 12*time.Second)
	defer cancel()
	rel, err := s.app.Updater.Check(ctx)
	if err != nil {
		if errors.Is(ctx.Err(), context.DeadlineExceeded) {
			return nil, errors.New("检查更新超时，请检查网络后重试")
		}
		// 框架会在来源报告的错误前添加内部前缀，界面只显示具体原因。
		return nil, errors.New(strings.TrimPrefix(err.Error(), "updater: all providers failed: github: "))
	}
	if rel == nil {
		return nil, nil
	}
	s.offered = "v" + rel.Version
	return &UpdateInfo{Version: s.offered, Size: rel.Artifact.Size}, nil
}

func (s *Service) DownloadUpdate(ctx context.Context, expected string) error {
	if !s.updateMu.TryLock() {
		return errors.New("正在检查或安装更新")
	}
	defer s.updateMu.Unlock()
	// 前端只能确认本次查到的版本，不能指定文件、链接或安装目录。
	if expected == "" || expected != s.offered || s.quitting.Load() {
		return errors.New("待安装版本已变化，请重新检查更新")
	}
	if err := s.app.Updater.DownloadAndInstall(ctx); err != nil {
		if errors.Is(err, os.ErrPermission) {
			return errors.New("当前程序目录不可写，请将程序移到可写目录后再更新")
		}
		if errors.Is(err, context.DeadlineExceeded) {
			return errors.New("下载更新超时，请检查网络后重试")
		}
		return errors.New("新版下载或完整性校验失败，原程序未替换，请重新检查更新")
	}
	return ctx.Err()
}

// 下载与重启分开，用户取消下载后即使校验恰好完成，也不会自动退出。
func (s *Service) InstallUpdate(ctx context.Context, expected string) error {
	if !s.updateMu.TryLock() {
		return errors.New("正在检查或安装更新")
	}
	defer s.updateMu.Unlock()
	if expected == "" || expected != s.offered || s.quitting.Load() || s.app.Updater.State() != updater.StateReady {
		return errors.New("更新包尚未就绪，请重新检查更新")
	}
	if !s.write.TryLock() {
		return errors.New("正在保存或应用配置，请完成后再更新")
	}
	defer s.write.Unlock()
	// 框架把当前程序旁的 .bak 用作回滚副本，已有同名文件时不能直接覆盖。
	exe, err := os.Executable()
	if err != nil {
		return errors.New("无法确定当前程序位置")
	}
	if _, err := os.Lstat(exe + ".bak"); !errors.Is(err, os.ErrNotExist) {
		return errors.New("无法创建更新回滚副本，请检查程序旁的同名 .bak 文件")
	}
	// 更新助手就绪后再退出单实例，避免关闭到托盘阻止程序替换。
	s.quitting.Store(true)
	if err := s.app.Updater.Restart(ctx); err != nil {
		s.quitting.Store(false)
		return errors.New("无法启动更新助手，请检查程序目录权限后重试")
	}
	return nil
}
