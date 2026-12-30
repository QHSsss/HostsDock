package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/QHSsss/HostsDock/internal/hosts"
)

func TestSnapshotRoundTrip(t *testing.T) {
	s, lib := testService(t)
	raw := []byte("\xef\xbb\xbf# 第一份\r\n127.0.0.1 original.test")
	if err := os.WriteFile(s.systemFile, raw, 0600); err != nil {
		t.Fatal(err)
	}
	view, err := s.ReadSnapshot("")
	if err != nil || view.Revision != hosts.Digest(raw) || view.Content != "# 第一份\n127.0.0.1 original.test" || view.Format != "UTF-8 BOM · CRLF" {
		t.Fatalf("system view: %+v %v", view, err)
	}
	one, err := s.BackupCurrent("切换前 / 第一份")
	if err != nil {
		t.Fatal(err)
	}
	two, err := s.BackupCurrent("")
	if err != nil || one == two {
		t.Fatalf("duplicate snapshots: %q %q %v", one, two, err)
	}
	files, err := s.Backups()
	if err != nil || len(files) != 2 {
		t.Fatalf("expected two snapshots: %v %v", files, err)
	}
	for _, item := range files {
		if !item.Manual || item.File == one && item.Label != "切换前 / 第一份" {
			t.Fatalf("missing metadata: %+v", item)
		}
	}
	copy, err := s.ReadSnapshot(one)
	if err != nil || copy != view {
		t.Fatalf("view identical backup: %+v %v", copy, err)
	}
	request := &RestoreRequest{File: one, Revision: copy.Revision, Scope: "full"}
	if _, err := s.Preview("", request, view.Revision, lib.Revision); err == nil {
		t.Fatal("identical files should not create a write request")
	}
	current := []byte("# later\n127.0.0.2 later.test\n")
	if err := os.WriteFile(s.systemFile, current, 0600); err != nil {
		t.Fatal(err)
	}
	if _, err := s.SnapshotProfile("", view.Revision); err == nil {
		t.Fatal("imported a different file from the one shown")
	}
	p, err := s.Preview("", request, hosts.Digest(current), lib.Revision)
	if err != nil || p.Before != string(current) || p.After != view.Content || p.AfterFormat != view.Format {
		t.Fatalf("preview: %+v %v", p, err)
	}
	if now, err := os.ReadFile(s.systemFile); err != nil || !bytes.Equal(now, current) {
		t.Fatal("preview changed the system file")
	}
	if out, err := s.Apply(p.Token); err != nil || out.Warning != "" {
		t.Fatalf("restore: %+v %v", out, err)
	}
	if restored, err := os.ReadFile(s.systemFile); err != nil || !bytes.Equal(restored, raw) {
		t.Fatalf("encoding or final line lost: %q", restored)
	}
	files, err = s.Backups()
	if err != nil || len(files) != 3 {
		t.Fatalf("missing pre-restore backup: %v %v", files, err)
	}
	for _, b := range files {
		if !b.Manual {
			old, err := s.ReadSnapshot(b.File)
			if err != nil || old.Revision != hosts.Digest(current) {
				t.Fatal("wrong pre-restore snapshot")
			}
			return
		}
	}
	t.Fatal("no automatic backup")
}

func TestSnapshotIsolation(t *testing.T) {
	s, lib := testService(t)
	if _, err := s.ReadSnapshot("../profiles.json"); err == nil {
		t.Fatal("non-backup path accepted")
	}
	if _, err := s.BackupCurrent(strings.Repeat("长", 25)); err == nil {
		t.Fatal("oversized label accepted")
	}
	s.write.Lock()
	_, err := s.BackupCurrent("busy")
	s.write.Unlock()
	if err == nil {
		t.Fatal("manual backup allowed during write")
	}
	file, err := s.BackupCurrent("before")
	if err != nil {
		t.Fatal(err)
	}
	snapshot, err := s.ReadSnapshot(file)
	if err != nil {
		t.Fatal(err)
	}
	request := &RestoreRequest{File: file, Revision: snapshot.Revision, Scope: "full"}
	current := []byte("127.0.0.1 new.test\n")
	if err := os.WriteFile(s.systemFile, current, 0600); err != nil {
		t.Fatal(err)
	}
	p, err := s.Preview("", request, hosts.Digest(current), lib.Revision)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(s.baseDir, "backups", file), []byte("# replaced"), 0600); err != nil {
		t.Fatal(err)
	}
	if _, err := s.Apply(p.Token); err == nil || !strings.Contains(err.Error(), "备份文件已变化") {
		t.Fatalf("replaced backup accepted: %v", err)
	}
	if _, err := s.Preview("", request, hosts.Digest(current), lib.Revision); err == nil {
		t.Fatal("stale snapshot was previewed")
	}
	if now, err := os.ReadFile(s.systemFile); err != nil || !bytes.Equal(now, current) {
		t.Fatal("failed restore changed system")
	}
}

func TestDeleteBackupOnlyConfirmedFile(t *testing.T) {
	s, lib := testService(t)
	first, err := s.BackupCurrent("同名备份")
	if err != nil {
		t.Fatal(err)
	}
	second, err := s.BackupCurrent("同名备份")
	if err != nil {
		t.Fatal(err)
	}
	// 备注、内容和时间完全相同的记录必须仍能独立删除。
	stamp := time.Now().Truncate(time.Second)
	for _, name := range []string{first, second} {
		if err = os.Chtimes(filepath.Join(s.baseDir, "backups", name), stamp, stamp); err != nil {
			t.Fatal(err)
		}
	}
	view, err := s.ReadSnapshot(first)
	if err != nil {
		t.Fatal(err)
	}
	current := []byte("# later\n")
	if err = os.WriteFile(s.systemFile, current, 0600); err != nil {
		t.Fatal(err)
	}
	req := &RestoreRequest{File: first, Revision: view.Revision, Scope: "full"}
	preview, err := s.Preview("", req, hosts.Digest(current), lib.Revision)
	if err != nil {
		t.Fatal(err)
	}
	if err = s.DeleteBackup(second, view.Revision); err != nil {
		t.Fatal(err)
	}
	if items, err := s.Backups(); err != nil || len(items) != 1 || items[0].File != first || s.pending == nil {
		t.Fatalf("unrelated snapshot or preview affected: %v %v", items, err)
	}
	if err = s.DeleteBackup(second, view.Revision); err == nil {
		t.Fatal("accepted a repeated deletion")
	}
	if err = s.DeleteBackup(first, view.Revision); err != nil {
		t.Fatal(err)
	}
	if _, err = s.Apply(preview.Token); err == nil || !strings.Contains(err.Error(), "预览已失效") {
		t.Fatalf("deleted backup retained a restore token: %v", err)
	}
	automatic, err := s.saveBackup(nil, false, "")
	if err != nil {
		t.Fatal(err)
	}
	if err = s.DeleteBackup(automatic, hosts.Digest(nil)); err != nil {
		t.Fatal(err)
	}
	if items, err := s.Backups(); err != nil || len(items) != 0 {
		t.Fatalf("remaining backups: %v %v", items, err)
	}
	if raw, err := os.ReadFile(s.systemFile); err != nil || !bytes.Equal(raw, current) {
		t.Fatal("deletion changed current hosts")
	}
	if after, err := s.Open(); err != nil || after.Revision != lib.Revision {
		t.Fatal("deletion changed saved profiles")
	}
}

func TestDeleteBackupGuards(t *testing.T) {
	s, _ := testService(t)
	name, err := s.BackupCurrent("确认前")
	if err != nil {
		t.Fatal(err)
	}
	view, err := s.ReadSnapshot(name)
	if err != nil {
		t.Fatal(err)
	}
	for _, invalid := range []string{"", s.systemFile, "../hosts", "../backups/" + name, "profiles.json", "another.bak"} {
		if err := s.DeleteBackup(invalid, view.Revision); err == nil {
			t.Fatalf("unsafe path accepted: %q", invalid)
		}
	}
	if err = s.DeleteBackup(name, ""); err == nil {
		t.Fatal("missing revision accepted")
	}
	s.write.Lock()
	err = s.DeleteBackup(name, view.Revision)
	s.write.Unlock()
	if err == nil {
		t.Fatal("deleted during a write")
	}
	path := filepath.Join(s.baseDir, "backups", name)
	external := []byte("# externally changed\n")
	if err = os.WriteFile(path, external, 0600); err != nil {
		t.Fatal(err)
	}
	if err = s.DeleteBackup(name, view.Revision); err == nil {
		t.Fatal("deleted a modified backup")
	}
	if raw, err := os.ReadFile(path); err != nil || !bytes.Equal(raw, external) {
		t.Fatal("modified backup lost")
	}
	if err = os.Link(path, path+".link"); err != nil {
		t.Fatal(err)
	}
	if err = s.DeleteBackup(name, hosts.Digest(external)); err == nil {
		t.Fatal("deleted a hard link")
	}
	if raw, err := os.ReadFile(path); err != nil || !bytes.Equal(raw, external) {
		t.Fatal("linked backup lost")
	}
	if current, err := s.ReadSnapshot(""); err != nil || current != view {
		t.Fatal("invalid deletion changed system file")
	}
}

func TestSnapshotManagedCopyAndEncoding(t *testing.T) {
	s, lib := testService(t)
	doc, err := hosts.Parse([]byte("# \xd6\xd0\xce\xc4\r\n"))
	if err != nil {
		t.Fatal(err)
	}
	raw, err := doc.Render(hosts.Change{Revision: doc.Revision, Target: lib.Profiles[1].ID, Content: "# 新规则\n127.0.0.1 example.test"})
	if err != nil {
		t.Fatal(err)
	}
	if err = os.WriteFile(s.systemFile, raw, 0600); err != nil {
		t.Fatal(err)
	}
	view, err := s.ReadSnapshot("")
	if err != nil || !strings.Contains(view.Content, "# 中文\n# >>> HostsDock") || !strings.Contains(view.Content, "# 新规则") {
		t.Fatalf("mixed content: %q %v", view.Content, err)
	}
	profile, err := s.SnapshotProfile("", view.Revision)
	if err != nil || profile.Content != "# 中文\n# 新规则\n127.0.0.1 example.test\n" {
		t.Fatalf("copy with markers: %q %v", profile.Content, err)
	}
	unchanged, err := s.Open()
	if err != nil || unchanged.Revision != lib.Revision {
		t.Fatal("preview changed saved profiles")
	}
}

func TestFullRestorePacket(t *testing.T) {
	doc, err := hosts.Parse([]byte("# original\n"))
	if err != nil {
		t.Fatal(err)
	}
	// 验证空文件和最大文件经过授权管道的序列化后，都不会变成普通停用操作。
	for _, raw := range [][]byte{{}, bytes.Repeat([]byte("#"), hosts.MaxFile)} {
		data, err := json.Marshal(hosts.Change{Revision: doc.Revision, Full: raw})
		if err != nil || len(data)+1 > maxPacket {
			t.Fatal("packet exceeds limit")
		}
		var change hosts.Change
		if err := json.Unmarshal(data, &change); err != nil || change.Full == nil {
			t.Fatal("lost full restore mode")
		}
		result, err := doc.Render(change)
		if err != nil || !bytes.Equal(result, raw) {
			t.Fatal("did not restore exact bytes")
		}
	}
	if _, err := doc.Render(hosts.Change{Full: []byte("# stale")}); !errors.Is(err, hosts.ErrChanged) {
		t.Fatal("accepted stale file")
	}
	for _, bad := range []hosts.Change{
		{Revision: doc.Revision, Full: []byte{0}},
		{Revision: doc.Revision, Full: []byte("# >>> HostsDock broken")},
		{Revision: doc.Revision, Full: []byte("# saved"), Target: "common"},
	} {
		if _, err := doc.Render(bad); err == nil {
			t.Fatal("invalid restore accepted")
		}
	}
}
