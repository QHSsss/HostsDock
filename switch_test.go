package main

import (
	"bytes"
	"errors"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"testing"

	"github.com/QHSsss/HostsDock/internal/hosts"
)

// 用临时文件替代真实系统路径和授权进程，测试不能更改本机解析状态。
func testService(t *testing.T) (*Service, Library) {
	t.Helper()
	dir := t.TempDir()
	if err := os.Mkdir(filepath.Join(dir, "backups"), 0700); err != nil {
		t.Fatal(err)
	}
	s := &Service{baseDir: dir, profileFile: filepath.Join(dir, "profiles.json"), systemFile: filepath.Join(dir, "hosts")}
	if err := os.WriteFile(s.systemFile, []byte("# outside\n"), 0600); err != nil {
		t.Fatal(err)
	}
	s.commit = func(change hosts.Change) (string, error) {
		data, err := os.ReadFile(s.systemFile)
		if err != nil {
			return "", err
		}
		doc, err := hosts.Parse(data)
		if err != nil {
			return "", err
		}
		body, err := doc.Render(change)
		if err != nil {
			return "", err
		}
		return "", saveBytes(s.systemFile, body)
	}
	lib, err := s.Open()
	if err != nil {
		t.Fatal(err)
	}
	return s, lib
}

func TestPreviewSwitchBackupRestore(t *testing.T) {
	s, lib := testService(t)
	lib.Profiles[0].Content = "127.0.0.1 common.test"
	lib, err := s.Save(lib)
	if err != nil {
		t.Fatal(err)
	}
	first, second := lib.Profiles[1], lib.Profiles[2]
	apply := func(id, archive string) Outcome {
		t.Helper()
		m, err := s.Inspect()
		if err != nil {
			t.Fatal(err)
		}
		var restore *RestoreRequest
		if archive != "" {
			snapshot, err := s.ReadSnapshot(archive)
			if err != nil {
				t.Fatal(err)
			}
			restore = &RestoreRequest{File: archive, Revision: snapshot.Revision, Scope: "managed"}
		}
		p, err := s.Preview(id, restore, m.Revision, lib.Revision)
		if err != nil {
			t.Fatal(err)
		}
		if restore != nil && (!strings.Contains(p.After, "# later") || !strings.Contains(p.After, first.ID) || !strings.Contains(p.Before, second.ID)) {
			t.Fatalf("managed preview does not show final file: %+v", p)
		}
		if now, _ := s.Inspect(); now != m {
			t.Fatal("preview wrote to disk")
		}
		out, err := s.Apply(p.Token)
		if err != nil || out.Warning != "" || out.Cancelled {
			t.Fatalf("apply: %v %+v", err, out)
		}
		if _, err = s.Apply(p.Token); err == nil {
			t.Fatal("accepted a used token")
		}
		return out
	}
	if out := apply(first.ID, ""); out.Machine.Active != first.ID || out.Machine.Changed {
		t.Fatal("first environment did not activate")
	}
	if out := apply(second.ID, ""); out.Machine.Active != second.ID {
		t.Fatal("second environment did not activate")
	}
	files, err := s.Backups()
	if err != nil || len(files) != 2 {
		t.Fatalf("backups: %v %v", files, err)
	}
	var restore string
	for _, b := range files {
		data, err := os.ReadFile(filepath.Join(s.baseDir, "backups", b.File))
		if err != nil {
			t.Fatal(err)
		}
		if bytes.Contains(data, []byte(first.ID)) && bytes.Contains(data, []byte("common.test")) {
			restore = b.File
		}
	}
	if restore == "" {
		t.Fatal("backup did not include common rules and previous environment")
	}
	file, err := os.OpenFile(s.systemFile, os.O_APPEND|os.O_WRONLY, 0600)
	if err != nil {
		t.Fatal(err)
	}
	_, err = file.WriteString("# later\n")
	file.Close()
	if err != nil {
		t.Fatal(err)
	}
	if out := apply("", restore); out.Machine.Active != first.ID {
		t.Fatal("backup was not restored")
	}
	if out := apply("", ""); out.Machine.Active != "" {
		t.Fatal("disable failed")
	}
	if data, err := os.ReadFile(s.systemFile); err != nil || string(data) != "# outside\n# later\n" {
		t.Fatalf("foreign change lost: %s", data)
	}
}

func TestUnexpectedChangesAndBadBackups(t *testing.T) {
	s, lib := testService(t)
	state, _ := s.Inspect()
	id := lib.Profiles[1].ID
	if _, err := s.Preview("", &RestoreRequest{File: "../profiles.json", Scope: "full"}, state.Revision, lib.Revision); err == nil {
		t.Fatal("path traversal")
	}
	p, err := s.Preview(id, nil, state.Revision, lib.Revision)
	if err != nil {
		t.Fatal(err)
	}
	if err = os.WriteFile(s.systemFile, []byte("# edited"), 0600); err != nil {
		t.Fatal(err)
	}
	if _, err = s.Apply(p.Token); !errors.Is(err, hosts.ErrChanged) {
		t.Fatalf("stale preview: %v", err)
	}
	if _, err = s.Preview(id, nil, state.Revision, lib.Revision); !errors.Is(err, hosts.ErrChanged) {
		t.Fatal("stale revision")
	}
	lib.Profiles[1].Name = "Changed"
	if _, err = s.Save(lib); err != nil {
		t.Fatal(err)
	}
	if _, err = s.Save(lib); err == nil {
		t.Fatal("stale library was saved")
	}
}

func TestPreviewUsesEditorLineNumbers(t *testing.T) {
	s, lib := testService(t)
	lib.Profiles[0].Content = "# 公共\r\n127.0.0.1 api.test\r\n"
	lib.Profiles[1].Content = "# 测试\n\n192.0.2.10 API.TEST"
	lib, err := s.Save(lib)
	if err != nil {
		t.Fatal(err)
	}
	state, _ := s.Inspect()
	_, err = s.Preview(lib.Profiles[1].ID, nil, state.Revision, lib.Revision)
	if err == nil || !strings.Contains(err.Error(), "公共规则第 2 行和当前环境第 3 行") {
		t.Fatalf("wrong source lines: %v", err)
	}
}

func TestSaveNeverAppliesAndPreventsActiveDeletion(t *testing.T) {
	s, lib := testService(t)
	state, _ := s.Inspect()
	id := lib.Profiles[1].ID
	p, err := s.Preview(id, nil, state.Revision, lib.Revision)
	if err != nil {
		t.Fatal(err)
	}
	out, err := s.Apply(p.Token)
	if err != nil {
		t.Fatal(err)
	}
	lib.Profiles[1].Content = "127.0.0.2 new.test"
	saved, err := s.Save(lib)
	if err != nil {
		t.Fatal(err)
	}
	now, _ := s.Inspect()
	if now.Revision != out.Machine.Revision || !now.Changed {
		t.Fatal("saved edits affected the system or lacked indicator")
	}
	saved.Profiles[1].ID = randomID()
	if _, err = s.Save(saved); err == nil || !strings.Contains(err.Error(), "先停用") {
		t.Fatalf("replaced active profile without reducing the count: %v", err)
	}
	unchanged, err := s.Open()
	if err != nil || unchanged.Revision != saved.Revision || unchanged.Profiles[1].ID != id {
		t.Fatalf("rejected save changed the library: %v", err)
	}
	saved.Profiles = saved.Profiles[:1]
	if _, err = s.Save(saved); err == nil {
		t.Fatal("deleted active profile")
	}
}

func TestCancelledConsentAndBusy(t *testing.T) {
	s, lib := testService(t)
	state, _ := s.Inspect()
	p, err := s.Preview(lib.Profiles[1].ID, nil, state.Revision, lib.Revision)
	if err != nil {
		t.Fatal(err)
	}
	s.commit = func(hosts.Change) (string, error) {
		if _, err := s.Apply(p.Token); err == nil {
			t.Fatal("nested apply allowed")
		}
		if _, err := s.Save(lib); err == nil {
			t.Fatal("save while applying")
		}
		return "", errCancelled
	}
	result, err := s.Apply(p.Token)
	if err != nil || !result.Cancelled || result.Machine != state {
		t.Fatalf("unexpected cancellation: %v %+v", err, result)
	}
}

func TestImportsAndLibraryGuards(t *testing.T) {
	if got, err := importText([]byte("# \xd6\xd0\xce\xc4\r\n")); err != nil || got != "# 中文\n" {
		t.Fatalf("GBK import: %q, %v", got, err)
	}
	if got, err := importText([]byte("\ufeff127.0.0.1 x.test\r\n")); err != nil || got != "127.0.0.1 x.test\n" {
		t.Fatalf("UTF-8 import: %q, %v", got, err)
	}
	if _, err := importText([]byte{0, 1}); err == nil {
		t.Fatal("binary input accepted")
	}
	s, lib := testService(t)
	lib.Profiles[1].Name = lib.Profiles[2].Name
	if _, err := s.Save(lib); err == nil {
		t.Fatal("duplicate name")
	}
	if err := os.WriteFile(s.profileFile, []byte("invalid"), 0600); err != nil {
		t.Fatal(err)
	}
	if _, err := s.Open(); err == nil {
		t.Fatal("bad library silently replaced")
	}
	if raw, _ := os.ReadFile(s.profileFile); string(raw) != "invalid" {
		t.Fatal("corrupt source lost")
	}
}

func TestEmbeddedDesktopResources(t *testing.T) {
	html, err := web.ReadFile("frontend/dist/index.html")
	if err != nil || !strings.Contains(string(html), "<title>HostsDock</title>") {
		t.Fatal("missing entry")
	}
	files := regexp.MustCompile(`(?:src|href)="/(assets/[^"]+)"`).FindAllSubmatch(html, -1)
	if len(files) < 2 {
		t.Fatal("bundle missing")
	}
	for _, match := range files {
		data, err := web.ReadFile("frontend/dist/" + string(match[1]))
		if err != nil || len(data) == 0 {
			t.Fatalf("missing asset: %s", match[1])
		}
		if strings.HasSuffix(string(match[1]), ".js") && !bytes.Contains(data, []byte("main.Service.")) {
			t.Fatal("missing desktop bridge")
		}
	}
	if !bytes.HasPrefix(icon, []byte("\x89PNG")) {
		t.Fatal("missing icon")
	}
}
