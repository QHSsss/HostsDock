package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"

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
