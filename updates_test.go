package main

import (
	"bytes"
	"context"
	"crypto/sha256"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/wailsapp/wails/v3/pkg/application"
	"github.com/wailsapp/wails/v3/pkg/updater"
)

type testReleaseTransport func(*http.Request) (*http.Response, error)

func (f testReleaseTransport) RoundTrip(r *http.Request) (*http.Response, error) {
	return f(r)
}

func releaseResponse(status int, body string) *http.Response {
	return &http.Response{
		StatusCode: status, Body: io.NopCloser(strings.NewReader(body)), ContentLength: int64(len(body)),
	}
}

const releaseSample = `{"tag_name":"v0.2.10","assets":[{"name":"HostsDock-v0.2.10-win-x64.exe","state":"uploaded","size":%d,"digest":"sha256:%x"}]}`

func TestCheckOfficialRelease(t *testing.T) {
	good := fmt.Sprintf(releaseSample, 42, sha256.Sum256([]byte("sample")))
	for _, tc := range []struct {
		name, current, data string
		status              int
		wantNew, wantError  bool
	}{
		{"numeric upgrade", "0.2.9", good, 200, true, false},
		{"stable after beta", "0.2.10-beta.1", good, 200, true, false},
		{"already current", "0.2.10", good, 200, false, false},
		{"no downgrade", "0.3.0", good, 200, false, false},
		{"prerelease", "0.2.9", strings.Replace(good, "{", `{"prerelease":true,`, 1), 200, false, true},
		{"draft", "0.2.9", strings.Replace(good, "{", `{"draft":true,`, 1), 200, false, true},
		{"wrong target", "0.2.9", strings.Replace(good, "x64", "arm64", 1), 200, false, true},
		{"wrong version", "0.2.9", strings.Replace(good, "v0.2.10-win", "v0.2.8-win", 1), 200, false, true},
		{"no digest", "0.2.9", strings.Replace(good, "sha256:", "", 1), 200, false, true},
		{"oversized", "0.2.9", strings.Replace(good, `"size":42`, `"size":999999999`, 1), 200, false, true},
		{"limited", "0.2.9", "", 403, false, true},
		{"malformed", "0.2.9", "{", 200, false, true},
	} {
		t.Run(tc.name, func(t *testing.T) {
			client := releaseClient()
			client.Transport = testReleaseTransport(func(r *http.Request) (*http.Response, error) {
				if r.Method != http.MethodGet || r.URL.String() != "https://api.github.com/repos/QHSsss/HostsDock/releases/latest" || r.Body != nil || r.Header.Get("Authorization") != "" {
					t.Fatal("unexpected request or local information")
				}
				return releaseResponse(tc.status, tc.data), nil
			})
			src := releaseSource{client}
			rel, err := src.Check(t.Context(), updater.CheckRequest{CurrentVersion: tc.current, Platform: "windows", Arch: "amd64"})
			if (err != nil) != tc.wantError || (rel != nil) != tc.wantNew {
				t.Fatalf("check: %+v, %v", rel, err)
			}
			if tc.wantNew && (rel.Version != "0.2.10" || rel.Verification == nil || len(rel.Verification.Digest) != sha256.Size || rel.Artifact.Size != 42) {
				t.Fatalf("incorrect release: %+v", rel)
			}
		})
	}
}

// 只使用框架的检查、暂存和校验，不创建窗口、不调用重启助手。
type updateTestHost struct {
	progress updater.Progress
}

func (h *updateTestHost) Emit(name string, data ...any) bool {
	if name == updater.EventDownloadProgress {
		h.progress = data[0].(updater.Progress)
	}
	return true
}

func (*updateTestHost) OnEvent(string, func(any)) func() { return func() {} }
func (*updateTestHost) OpenWindow(updater.WindowOptions) updater.WindowHandle {
	panic("unexpected window")
}
func (*updateTestHost) Quit() { panic("unexpected exit") }

func TestVerifiedUpdateDownload(t *testing.T) {
	payload := strings.Repeat("verified payload", 12000)
	manifest := fmt.Sprintf(releaseSample, len(payload), sha256.Sum256([]byte(payload)))
	client := releaseClient()
	body := payload
	client.Transport = testReleaseTransport(func(r *http.Request) (*http.Response, error) {
		if r.URL.Host == "api.github.com" {
			return releaseResponse(200, manifest), nil
		}
		if r.URL.String() != "https://github.com/QHSsss/HostsDock/releases/download/v0.2.10/HostsDock-v0.2.10-win-x64.exe" {
			t.Fatal("download did not use the verified version")
		}
		res := releaseResponse(200, body)
		res.ContentLength = -1
		return res, nil
	})
	host := &updateTestHost{}
	u := updater.New(host)
	if err := u.Init(updater.Config{CurrentVersion: "0.2.9", Providers: []updater.Provider{releaseSource{client}}, Window: updater.WindowNone}); err != nil {
		t.Fatal(err)
	}
	s := &Service{app: &application.App{Updater: u}}
	ctx := t.Context()
	if err := s.DownloadUpdate(ctx, "v0.2.10"); err == nil {
		t.Fatal("accepted an unchecked update")
	}
	s.updateMu.Lock()
	if _, err := s.CheckForUpdate(ctx); err == nil {
		t.Fatal("concurrent check bypassed lock")
	}
	s.updateMu.Unlock()
	rel, err := s.CheckForUpdate(ctx)
	if err != nil || rel == nil || rel.Version != "v0.2.10" {
		t.Fatalf("check: %+v %v", rel, err)
	}
	if err := s.DownloadUpdate(ctx, "v9.9.9"); err == nil {
		t.Fatal("accepted a different version")
	}
	if err := s.InstallUpdate(ctx, rel.Version); err == nil {
		t.Fatal("unverified install was not blocked")
	}
	for _, body = range []string{payload[1:], payload + "x", "X" + payload[1:]} {
		if err := s.DownloadUpdate(ctx, rel.Version); err == nil || u.State() == updater.StateReady {
			t.Fatal("wrong length or corrupted payload accepted")
		}
	}
	body = payload
	if err := s.DownloadUpdate(ctx, rel.Version); err != nil {
		t.Fatal(err)
	}
	path := u.DownloadedPath()
	if path == "" || !strings.HasPrefix(filepath.Base(filepath.Dir(path)), "wails-update-") {
		t.Fatal("missing test staging file")
	}
	defer os.Remove(filepath.Dir(path))
	defer os.Remove(path)
	got, err := os.ReadFile(path)
	if err != nil || !bytes.Equal(got, []byte(payload)) || host.progress.Written != rel.Size || host.progress.Total != rel.Size {
		t.Fatalf("staging or progress failed: %+v %v", host.progress, err)
	}
	s.write.Lock()
	if err := s.InstallUpdate(ctx, rel.Version); err == nil {
		t.Fatal("would restart while applying a profile")
	}
	s.write.Unlock()
	manifest = "{}"
	if _, err := s.CheckForUpdate(ctx); err == nil {
		t.Fatal("expected a failed recheck")
	}
	if err := s.DownloadUpdate(ctx, rel.Version); err == nil {
		t.Fatal("reused a stale update after failed recheck")
	}
}

func TestUpdateNetworkBounds(t *testing.T) {
	client := releaseClient()
	for _, address := range []string{"http://github.com/file", "https://example.test/file", "https://github.com.example.test/file"} {
		req, _ := http.NewRequest(http.MethodGet, address, nil)
		if client.CheckRedirect(req, nil) == nil {
			t.Fatalf("unsafe redirect: %s", address)
		}
	}
	client.Transport = testReleaseTransport(func(r *http.Request) (*http.Response, error) {
		return nil, r.Context().Err()
	})
	ctx, cancel := context.WithCancel(t.Context())
	cancel()
	src := releaseSource{client}
	if err := src.Download(ctx, &updater.Release{}, io.Discard, func(int64, int64) {}); err == nil {
		t.Fatal("cancelled download succeeded")
	}
}
