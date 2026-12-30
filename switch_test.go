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

func TestReplaceLegacyEnvironmentAndRestoreOriginal(t *testing.T) {
	s, lib := testService(t)
	// 旧版软件块外和当前环境都指向旧地址，公共规则只有注释。
	original := []byte("\xef\xbb\xbf# 原文件\r\n192.0.2.197 app.test api.test\r\n127.0.0.1 only-old.test")
	lib.Profiles[0].Content = "# 公共规则\n"
	lib.Profiles[1].Content = "192.0.2.197 app.test api.test"
	lib.Profiles[2].Content = "192.0.2.196 app.test api.test"
	lib, err := s.Save(lib)
	if err != nil {
		t.Fatal(err)
	}
	first, second := lib.Profiles[1].ID, lib.Profiles[2].ID
	doc, err := hosts.Parse(original)
	if err != nil {
		t.Fatal(err)
	}
	rules, _ := lib.rules(first)
	legacy, err := doc.Render(hosts.Change{Revision: doc.Revision, Target: first, Content: rules})
	if err != nil {
		t.Fatal(err)
	}
	if err = os.WriteFile(s.systemFile, legacy, 0600); err != nil {
		t.Fatal(err)
	}
	state, err := s.Inspect()
	if err != nil || state.Active != first || !state.Changed {
		t.Fatalf("legacy configuration cannot be reapplied: %+v %v", state, err)
	}
	p, err := s.Preview(second, nil, state.Revision, lib.Revision)
	if err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(p.Before, "only-old.test") || strings.Contains(p.After, "only-old.test") ||
		strings.Contains(p.After, "192.0.2.197") || !strings.Contains(p.After, "192.0.2.196 app.test api.test") {
		t.Fatalf("incomplete replacement preview: %+v", p)
	}
	if raw, err := os.ReadFile(s.systemFile); err != nil || !bytes.Equal(raw, legacy) {
		t.Fatal("preview modified hosts")
	}
	if _, err := os.Stat(filepath.Join(s.baseDir, originalFile)); !errors.Is(err, os.ErrNotExist) {
		t.Fatal("preview wrote recovery state")
	}
	out, err := s.Apply(p.Token)
	if err != nil || out.Machine.Active != second || out.Machine.Changed {
		t.Fatalf("switch failed: %+v %v", out, err)
	}
	view, err := s.ReadSnapshot("")
	if err != nil || view.Content != p.After {
		t.Fatal("written content differs from preview")
	}
	archives, err := s.Backups()
	if err != nil || len(archives) != 1 {
		t.Fatalf("expected one pre-switch backup: %v %v", archives, err)
	}
	if err = s.DeleteBackup(archives[0].File, hosts.Digest(legacy)); err != nil {
		t.Fatal(err)
	}
	// 模拟重新打开程序，清理历史备份后仍然能在连续切换后还原原文件。
	reopened := &Service{baseDir: s.baseDir, profileFile: s.profileFile, systemFile: s.systemFile, commit: s.commit}
	if opened, err := reopened.Open(); err != nil || opened.Revision != lib.Revision {
		t.Fatal("opening changed the library")
	}
	if current, err := reopened.Inspect(); err != nil || current != out.Machine {
		t.Fatal("startup changed the active file")
	}
	for _, id := range []string{first, second, ""} {
		p, err = reopened.Preview(id, nil, out.Machine.Revision, lib.Revision)
		if err != nil {
			t.Fatal(err)
		}
		out, err = reopened.Apply(p.Token)
		if err != nil || out.Machine.Active != id || out.Machine.Changed {
			t.Fatalf("switch to %q: %+v %v", id, out, err)
		}
	}
	if raw, err := os.ReadFile(s.systemFile); err != nil || !bytes.Equal(raw, original) {
		t.Fatalf("original bytes not restored: %q %v", raw, err)
	}
}

func TestStartupAndRecoveryGuards(t *testing.T) {
	s, lib := testService(t)
	initial, err := s.Inspect()
	if err != nil || initial.Active != "" || initial.Revision != hosts.Digest([]byte("# outside\n")) {
		t.Fatalf("unexpected first-run state: %+v %v", initial, err)
	}
	if backups, err := s.Backups(); err != nil || len(backups) != 0 {
		t.Fatal("startup created a backup")
	}
	p, err := s.Preview(lib.Profiles[1].ID, nil, initial.Revision, lib.Revision)
	if err != nil {
		t.Fatal(err)
	}
	out, err := s.Apply(p.Token)
	if err != nil {
		t.Fatal(err)
	}
	if err = os.WriteFile(filepath.Join(s.baseDir, originalFile), []byte("incomplete"), 0600); err != nil {
		t.Fatal(err)
	}
	if _, err = s.Preview("", nil, out.Machine.Revision, lib.Revision); err == nil {
		t.Fatal("corrupted original was accepted")
	}
	if state, err := s.Inspect(); err != nil || state != out.Machine {
		t.Fatal("failed recovery modified the active file")
	}
}

func TestRestoreWholeBackupStartsNewSwitch(t *testing.T) {
	s, lib := testService(t)
	if err := os.WriteFile(s.systemFile, nil, 0600); err != nil {
		t.Fatal(err)
	}
	// 在另一份原文件上恢复整份环境备份时，停用要恢复本次切换前的空文件。
	doc, _ := hosts.Parse([]byte("# different machine"))
	saved, err := doc.Render(hosts.Change{
		Revision: doc.Revision, Target: lib.Profiles[1].ID, Replace: true, Content: "192.0.2.10 app.test",
	})
	if err != nil {
		t.Fatal(err)
	}
	file, err := s.saveBackup(saved, true, "")
	if err != nil {
		t.Fatal(err)
	}
	req := &RestoreRequest{File: file, Revision: hosts.Digest(saved), Scope: "full"}
	preview, err := s.Preview("", req, hosts.Digest(nil), lib.Revision)
	if err != nil {
		t.Fatal(err)
	}
	applied, err := s.Apply(preview.Token)
	if err != nil || applied.Machine.Revision != req.Revision {
		t.Fatalf("full restore: %+v %v", applied, err)
	}
	stop, err := s.Preview("", nil, applied.Machine.Revision, lib.Revision)
	if err != nil || stop.After != "" {
		t.Fatalf("unexpected stop preview: %+v %v", stop, err)
	}
	restored, err := s.Apply(stop.Token)
	if err != nil || restored.Machine.Revision != hosts.Digest(nil) {
		t.Fatalf("empty original lost: %+v %v", restored, err)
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

func TestCommonPreviewKeepsActiveEnvironmentAndRecovery(t *testing.T) {
	s, lib := testService(t)
	id := lib.Profiles[1].ID
	lib.Profiles[0].Content = "# 共用\n127.0.0.1 before.test"
	lib.Profiles[1].Content = "192.0.2.20 live.test"
	lib, err := s.Save(lib)
	if err != nil {
		t.Fatal(err)
	}
	state, _ := s.Inspect()
	p, err := s.Preview(id, nil, state.Revision, lib.Revision)
	if err != nil || p.Common != nil {
		t.Fatal("ordinary environment switch failed", err)
	}
	enabled, err := s.Apply(p.Token)
	if err != nil || enabled.Machine.Changed {
		t.Fatal("could not activate environment", err)
	}
	// 已保存的环境可能还没应用，不允许公共规则将它顺带发布。
	lib.Profiles[1].Content = "192.0.2.99 draft.test"
	lib.Profiles[0].Content = "# 共用\n127.0.0.1 after.test"
	lib, err = s.Save(lib)
	if err != nil {
		t.Fatal(err)
	}
	p, err = s.Preview("common", nil, enabled.Machine.Revision, lib.Revision)
	if err != nil || p.Target != id || p.Common == nil || p.Common.Before != "# 共用\n127.0.0.1 before.test" || p.Common.After != lib.Profiles[0].Content {
		t.Fatalf("unscoped preview: %+v %v", p, err)
	}
	if p.After != strings.Replace(p.Before, "before.test", "after.test", 1) || !strings.Contains(p.After, "live.test") {
		t.Fatalf("preview changed the environment: %s", p.After)
	}
	if now, _ := s.Inspect(); now.Revision != enabled.Machine.Revision || !now.CommonChanged {
		t.Fatal("preview wrote to system or missed pending public rules")
	}
	out, err := s.Apply(p.Token)
	if err != nil || out.Machine.Active != id || !out.Machine.Changed || out.Machine.CommonChanged {
		t.Fatalf("lost active environment or pending edits: %+v %v", out, err)
	}
	copy, err := s.SnapshotProfile("", out.Machine.Revision)
	if err != nil || copy.Content != lib.Profiles[0].Content+"\n\n192.0.2.20 live.test\n" {
		t.Fatalf("unexpected imported content: %+v %v", copy, err)
	}
	if _, err = s.Preview("common", nil, out.Machine.Revision, lib.Revision); err == nil {
		t.Fatal("would write identical rules")
	}
	stop, err := s.Preview("", nil, out.Machine.Revision, lib.Revision)
	if err != nil || stop.After != "# outside\n" {
		t.Fatal("common update changed the recovery point", err)
	}
}

func TestAddMissingGapWithoutReapplyingEnvironment(t *testing.T) {
	s, lib := testService(t)
	lib.Profiles[0].Content = "# 公共\n127.0.0.1 shared.test\n"
	lib.Profiles[1].Content = "# 本地\n192.0.2.20 live.test"
	lib, err := s.Save(lib)
	if err != nil {
		t.Fatal(err)
	}
	// 复现 0.2.4 已启用的文件，公共段和环境段使用不同换行。
	id := lib.Profiles[1].ID
	before := "# >>> HostsDock " + id + " 0 full\r\n# 公共\n127.0.0.1 shared.test\r\n"
	after := "# --- HostsDock environment\r\n# 本地\n192.0.2.20 live.test\r\n# <<< HostsDock\r\n"
	if err = os.WriteFile(s.systemFile, []byte(before+after), 0600); err != nil {
		t.Fatal(err)
	}
	state, err := s.Inspect()
	if err != nil || !state.MissingGap || state.Changed || state.CommonChanged || state.Active != id {
		t.Fatalf("spacing should not mark a profile modified: %+v %v", state, err)
	}
	p, err := s.Preview("common", nil, state.Revision, lib.Revision)
	if err != nil || p.Common == nil || p.Common.Before != p.Common.After || p.Target != id {
		t.Fatalf("wrong spacing preview: %+v %v", p, err)
	}
	if raw, err := os.ReadFile(s.systemFile); err != nil || string(raw) != before+after {
		t.Fatal("spacing applied without user consent")
	}
	result, err := s.Apply(p.Token)
	if err != nil || result.Machine.MissingGap || result.Machine.Changed || result.Machine.Active != id {
		t.Fatalf("unexpected state after formatting: %+v %v", result, err)
	}
	if raw, err := os.ReadFile(s.systemFile); err != nil || string(raw) != before+"\r\n"+after {
		t.Fatalf("expected exactly one extra blank line: %q %v", raw, err)
	}
	if _, err := s.Preview("common", nil, result.Machine.Revision, lib.Revision); err == nil {
		t.Fatal("would insert another blank line")
	}
}

func TestStandaloneCommonPreservesSystemFile(t *testing.T) {
	s, lib := testService(t)
	original := []byte("\xef\xbb\xbf# 原有内容\r\n192.0.2.3 keep.test")
	if err := os.WriteFile(s.systemFile, original, 0600); err != nil {
		t.Fatal(err)
	}
	if _, err := s.Preview("common", nil, hosts.Digest(original), lib.Revision); err == nil || !strings.Contains(err.Error(), "没有可应用") {
		t.Fatalf("empty common rules should not change the system: %v", err)
	}
	for _, common := range []string{"127.0.0.1 new.test", "192.0.2.10 changed.test", "# 清空"} {
		lib.Profiles[0].Content = common
		var err error
		lib, err = s.Save(lib)
		if err != nil {
			t.Fatal(err)
		}
		state, _ := s.Inspect()
		p, err := s.Preview("common", nil, state.Revision, lib.Revision)
		if err != nil || p.Common == nil || !strings.Contains(p.After, "keep.test") {
			t.Fatalf("standalone preview: %+v %v", p, err)
		}
		out, err := s.Apply(p.Token)
		if err != nil || out.Machine.Active != p.Target || out.Machine.Changed {
			t.Fatalf("standalone update: %+v %v", out, err)
		}
		raw, err := os.ReadFile(s.systemFile)
		if err != nil || !bytes.HasPrefix(raw, original) {
			t.Fatalf("system rules changed: %q %v", raw, err)
		}
		if common == "# 清空" {
			if !bytes.Equal(raw, original) || p.Target != "" {
				t.Fatal("removing public rules failed to restore original bytes")
			}
		} else if p.Target != "common" || !bytes.Contains(raw, []byte(common)) {
			t.Fatal("public mapping not applied")
		}
	}
}

func TestClearingLegacyWholeCommonShowsFullRecovery(t *testing.T) {
	s, lib := testService(t)
	original := []byte("192.0.2.10 original.test\n")
	doc, _ := hosts.Parse(original)
	legacy, err := doc.Render(hosts.Change{Revision: doc.Revision, Target: "common", Content: "127.0.0.1 old.test", Replace: true})
	if err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(s.systemFile, legacy, 0600); err != nil {
		t.Fatal(err)
	}
	if err := saveBytes(filepath.Join(s.baseDir, originalFile), append([]byte(doc.Revision+"\n"), original...)); err != nil {
		t.Fatal(err)
	}
	p, err := s.Preview("common", nil, hosts.Digest(legacy), lib.Revision)
	if err != nil || p.Common != nil || p.Target != "" || p.After != string(original) {
		t.Fatalf("recovery hidden behind a partial diff: %+v %v", p, err)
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
